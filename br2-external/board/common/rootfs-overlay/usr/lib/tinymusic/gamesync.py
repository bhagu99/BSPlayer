#!/usr/bin/env python3
"""BSPlayer retro games downloader.

Started by the player (src/player/games.c) from the Retro Games view. It
copies the Game Boy and Game Boy Color homebrew library of Homebrew Hub
(https://hh.gbdev.io, run by the gbdev community) to the SD card or a USB
drive: one folder per entry with the ROM and a screenshot, plus catalog.tsv,
which the player reads. After that the games play without a network.

Every entry stays the work of its authors, under the terms they released it
with; Homebrew Hub lists them. Nothing here is bundled in the system image.

  gamesync.py DEST

Output, one line each, fields separated by tabs:
  status  TEXT
  total   N                      entries found in the catalogue
  progress DONE TOTAL OK FAILED
  done    OK FAILED TOTAL
  error   MESSAGE

Storage is mounted read-only by BSPlayer: the file system holding DEST is
remounted read-write while this runs, and read-only again at the end. An
interrupted run continues where it stopped the next time (files already
there are kept).
"""

import io
import json
import os
import shutil
import signal
import subprocess
import sys
import threading
import time
import urllib.parse
import urllib.request
import zipfile
from concurrent.futures import ThreadPoolExecutor

API = 'https://hh3.gbdev.io/api/search'
STATIC = 'https://hh3.gbdev.io/static'
PLATFORMS = ('GB', 'GBC')
UA = 'BSPlayer-gamesync/1'
ROM_EXT = ('.gb', '.gbc', '.cgb')
IMG_EXT = ('.png', '.jpg', '.jpeg')
IMG_MAX = 600 * 1024        # bytes: covers can be large, screenshots are small
ROM_MAX = 8 * 1024 * 1024   # the largest Game Boy Color cartridges
MIN_FREE = 64 * 1024 * 1024
WORKERS = 4
CATALOG = 'catalog.tsv'
CATALOG_MAGIC = '#bsplayer-games 1'

stop = threading.Event()
out_lock = threading.Lock()


def say(*fields):
    line = '\t'.join(str(f).replace('\t', ' ').replace('\n', ' ') for f in fields)
    with out_lock:
        sys.stdout.write(line + '\n')
        sys.stdout.flush()


def friendly(e):
    s = str(e)
    low = s.lower()
    if 'certificate' in low and ('not yet valid' in low or 'expired' in low):
        return 'the clock is wrong (secure connection refused); wait for the time to be set'
    if 'name or service not known' in low or 'temporary failure in name resolution' in low:
        return 'no internet connection'
    if 'timed out' in low:
        return 'the server did not answer in time'
    return s[:150]


def fetch(url, limit, tries=3):
    last = None
    for i in range(tries):
        if stop.is_set():
            raise RuntimeError('stopped')
        try:
            req = urllib.request.Request(url, headers={'User-Agent': UA})
            with urllib.request.urlopen(req, timeout=30) as r:
                n = r.headers.get('Content-Length')
                if n and n.isdigit() and int(n) > limit:
                    raise ValueError('too large (%s bytes)' % n)
                data = r.read(limit + 1)
                if len(data) > limit:
                    raise ValueError('too large')
                return data
        except ValueError:
            raise
        except Exception as e:  # network errors: try again
            last = e
            time.sleep(1 + 2 * i)
    raise last


def safe_name(s):
    keep = ''.join(c if c.isalnum() or c in '._-' else '_' for c in s)
    return keep.strip('._')[:80] or 'entry'


def clean(s):
    return ' '.join(str(s or '').split())


def developer(e):
    d = e.get('developer')
    if isinstance(d, list):
        names = [clean(x.get('name')) if isinstance(x, dict) else clean(x) for x in d]
        return ', '.join(n for n in names if n)[:120]
    if isinstance(d, dict):
        return clean(d.get('name'))
    return clean(d)


def pick_rom(files):
    """the file to download: the default playable ROM, else any ROM, else a zip"""
    best, rank = None, 99
    for f in files or []:
        if not isinstance(f, dict) or not f.get('filename'):
            continue
        name = f['filename']
        ext = os.path.splitext(name)[1].lower()
        if ext in ROM_EXT:
            r = 0 if f.get('default') and f.get('playable') else 1 if f.get('playable') else 2
        elif ext == '.zip':
            r = 3 if f.get('playable') or f.get('default') else 4
        else:
            continue
        if r < rank:
            best, rank = name, r
    return best


def pick_image(shots):
    names = [s for s in shots or [] if isinstance(s, str) and os.path.splitext(s)[1].lower() in IMG_EXT]
    # in-game screenshots (160 x 144) before covers, which can be large
    names.sort(key=lambda s: 1 if 'cover' in s.lower() else 0)
    return names[:3]


def mount_of(path):
    """(mount point, options) of the file system holding path"""
    path = os.path.realpath(path)
    best, opts = '/', ''
    try:
        with open('/proc/mounts') as f:
            for line in f:
                p = line.split()
                if len(p) < 4:
                    continue
                mnt = p[1].replace('\\040', ' ')
                if (path == mnt or path.startswith(mnt.rstrip('/') + '/')) and len(mnt) >= len(best):
                    best, opts = mnt, p[3]
    except OSError:
        pass
    return best, opts.split(',')


def remount(mnt, mode):
    return subprocess.call(['mount', '-o', 'remount,' + mode, mnt],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) == 0


def catalogue():
    """every entry; sorted by slug so the pages do not overlap (the default
    order, by date added, has ties)"""
    def page(plat, n):
        q = urllib.parse.urlencode({'platform': plat, 'page': n, 'sort': 'slug', 'order': 'asc'})
        return json.loads(fetch(API + '?' + q, 4 * 1024 * 1024).decode('utf-8'))

    entries = {}
    for plat in PLATFORMS:
        first = page(plat, 1)
        pages = int(first.get('page_total') or 1)
        say('status', 'Reading the catalogue (%s, %d pages)' % (plat, pages))
        with ThreadPoolExecutor(WORKERS) as pool:
            rest = list(pool.map(lambda n: page(plat, n), range(2, pages + 1)))
        for j in [first] + rest:
            for e in j.get('entries') or []:
                if isinstance(e, dict) and e.get('slug'):
                    entries.setdefault(e['slug'], e)
    return sorted(entries.values(), key=lambda e: e['slug'])


def write_catalog(dest, rows):
    rows = sorted(rows, key=lambda r: r[3].lower())
    tmp = os.path.join(dest, CATALOG + '.tmp')
    with open(tmp, 'w', encoding='utf-8') as f:
        f.write(CATALOG_MAGIC + '\n')
        f.write('#slug\tplatform\ttype\ttitle\tdeveloper\tdate\trom\timage\ttags\n')
        for r in rows:
            f.write('\t'.join(clean(x) for x in r) + '\n')
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, os.path.join(dest, CATALOG))


def existing(folder, base, exts):
    for x in exts:
        p = os.path.join(folder, base + x)
        if os.path.isfile(p) and os.path.getsize(p) > 0:
            return base + x
    return None


def save(path, data):
    tmp = path + '.part'
    with open(tmp, 'wb') as f:
        f.write(data)
    os.replace(tmp, path)


def get_entry(dest, e):
    """downloads one entry; returns its catalogue row, None when unusable"""
    slug = e['slug']
    base = '%s/%s/entries/%s/' % (STATIC, e.get('basepath') or 'database-gb', urllib.parse.quote(slug))
    folder_name = safe_name(slug)
    folder = os.path.join(dest, folder_name)
    rom = existing(folder, 'game', ('.gb', '.gbc'))
    if not rom:
        name = pick_rom(e.get('files'))
        if not name:
            return None
        data = fetch(base + urllib.parse.quote(name), ROM_MAX)
        ext = os.path.splitext(name)[1].lower()
        if ext == '.zip':
            with zipfile.ZipFile(io.BytesIO(data)) as z:
                roms = [i for i in z.infolist()
                        if os.path.splitext(i.filename)[1].lower() in ROM_EXT and i.file_size <= ROM_MAX]
                if not roms:
                    return None
                i = max(roms, key=lambda i: i.file_size)
                ext = os.path.splitext(i.filename)[1].lower()
                data = z.read(i)
        if len(data) < 0x150:
            return None
        os.makedirs(folder, exist_ok=True)
        rom = 'game' + ('.gb' if ext == '.gb' else '.gbc')
        save(os.path.join(folder, rom), data)
    img = existing(folder, 'shot', IMG_EXT)
    if not img:
        for name in pick_image(e.get('screenshots')):
            try:
                data = fetch(base + urllib.parse.quote(name), IMG_MAX, tries=2)
            except Exception:
                continue
            ext = os.path.splitext(name)[1].lower()
            img = 'shot' + ('.png' if ext == '.png' else '.jpg')
            save(os.path.join(folder, img), data)
            break
    plat = (e.get('platform') or '').upper()
    if plat not in PLATFORMS:
        plat = 'GBC' if rom.endswith('.gbc') else 'GB'
    tags = ','.join(clean(t) for t in (e.get('tags') or []) if isinstance(t, str))[:200]
    return (slug, plat, clean(e.get('typetag')) or 'game', clean(e.get('title')) or slug,
            developer(e), clean(e.get('date'))[:10], folder_name + '/' + rom,
            folder_name + '/' + img if img else '', tags)


def run(dest):
    say('status', 'Connecting to Homebrew Hub')
    entries = catalogue()
    limit = os.environ.get('GAMESYNC_LIMIT', '')  # tests: only the first N entries
    if limit.isdigit():
        entries = entries[:int(limit)]
    total = len(entries)
    say('total', total)
    if not total:
        say('error', 'the catalogue is empty')
        return 1
    if shutil.disk_usage(dest).free < MIN_FREE:
        say('error', 'not enough free space (64 MB needed)')
        return 1
    rows, done, ok, failed = [], 0, 0, 0
    lock = threading.Lock()
    last_write = time.time()

    def one(e):
        nonlocal done, ok, failed, last_write
        row, err = None, None
        try:
            row = get_entry(dest, e)
        except Exception as x:
            err = x
        with lock:
            done += 1
            if row:
                rows.append(row)
                ok += 1
            else:
                failed += 1
                if err and not stop.is_set():
                    sys.stderr.write('gamesync: %s: %s\n' % (e.get('slug'), err))
            say('progress', done, total, ok, failed)
            if time.time() - last_write > 20:  # games appear while it runs
                last_write = time.time()
                write_catalog(dest, list(rows))

    with ThreadPoolExecutor(WORKERS) as pool:
        for e in entries:
            pool.submit(one, e)
    write_catalog(dest, rows)
    if stop.is_set():
        say('error', 'stopped')
        return 1
    say('done', ok, failed, total)
    return 0


def main():
    if len(sys.argv) != 2:
        sys.stderr.write('usage: gamesync.py DEST\n')
        return 2
    dest = sys.argv[1]

    def on_term(sig, frame):
        stop.set()
    signal.signal(signal.SIGTERM, on_term)
    signal.signal(signal.SIGINT, on_term)

    mnt, opts = mount_of(os.path.dirname(dest.rstrip('/')) or '/')
    remounted = False
    if 'ro' in opts:
        if not remount(mnt, 'rw'):
            say('error', 'cannot write to %s' % mnt)
            return 1
        remounted = True
    try:
        os.makedirs(dest, exist_ok=True)
        return run(dest)
    except Exception as e:
        say('error', friendly(e))
        return 1
    finally:
        try:
            os.sync()
        except Exception:
            pass
        if remounted and not remount(mnt, 'ro'):
            time.sleep(1)
            remount(mnt, 'ro')


if __name__ == '__main__':
    sys.exit(main())
