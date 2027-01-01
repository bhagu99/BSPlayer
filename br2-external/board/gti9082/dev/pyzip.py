#!/usr/bin/env python3.12
"""Python programs as one compiled file: the phone need not compile them at every start.
  pyzip.py lib LIB BUILDDIR OUT.zip    Python's own library
  pyzip.py ytdlp YT-DLP OUT            yt-dlp's release file
Has to run on the same series of Python as the phone's (the compiled form differs)."""
import importlib._bootstrap_external as be
import os
import sys
import zipfile

SKIP = ("test", "idlelib", "tkinter", "turtledemo", "lib2to3", "ensurepip", "pydoc_data", "config-", "__pycache__",
        "site-packages", "curses", "dbm", "sqlite3", "venv", "msilib")


def add(z, name, data):
    i = zipfile.ZipInfo(name, (2026, 1, 1, 0, 0, 0))
    i.external_attr = 0o644 << 16
    z.writestr(i, data)


def compiled(src, name):
    # unchecked: no comparing with a source file that is not there
    return be._code_to_hash_pyc(compile(src, name, "exec", dont_inherit=True, optimize=0), b"\0" * 8, False)


def lib(top, build, out):
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        for root in (top, build):
            for d, dirs, files in os.walk(root):  # not sorted(): dirs[:] has to stop it going deeper
                dirs[:] = sorted(x for x in dirs if not x.startswith(SKIP) and x != "tests")
                for f in sorted(files):
                    p = os.path.join(d, f)
                    n = os.path.relpath(p, root)
                    if n.endswith(".py") and (root == top or n.startswith("_sysconfigdata")):
                        add(z, n + "c", compiled(open(p, "rb").read(), n))


def ytdlp(src, out):
    with zipfile.ZipFile(src) as i, zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        for n in sorted(i.namelist()):
            b = i.read(n)
            if n.endswith("/"):
                continue
            if n.endswith(".py"):
                add(z, n + "c", compiled(b, n))
                if n != "yt_dlp/version.py":  # ythelper.py reads that one
                    continue
            add(z, n, b)


if __name__ == "__main__":
    {"lib": lib, "ytdlp": ytdlp}[sys.argv[1]](*sys.argv[2:])
