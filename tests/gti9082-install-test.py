#!/usr/bin/env python3
"""Installs, updates, rolls back and removes BSPlayer of the GT-I9082 on made-up
partitions: sysinstall, bsp-start, mkboot and sysupdate as they are on the phone.
  gti9082-install-test.py OUTDIR      needs cc, zlib, busybox, curl"""
import functools, gzip, hashlib, http.server, os, re, shutil, struct, subprocess, sys, tarfile, threading

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
B = ROOT + "/br2-external/board/gti9082"
OUT = os.path.abspath(sys.argv[1])
SIZE, PAGE = 8 << 20, 4096
bad = 0


def ck(what, ok, more=""):
    global bad
    print("install: %s: %s" % (what, "ok" if ok else "FAILED " + str(more)))
    bad += not ok


def sh(cmd, **env):
    # init and su give their programs this umask: what they make is for root only
    r = subprocess.run(cmd, env={**os.environ, **env}, capture_output=True, text=True, timeout=60, preexec_fn=lambda: os.umask(0o077))
    return r.returncode, r.stdout + r.stderr


def text(p):
    return open(p).read().strip() if os.path.exists(p) else None


shutil.rmtree(OUT, ignore_errors=True)
os.makedirs(OUT + "/parts"), os.makedirs(OUT + "/system/framework")
BB = shutil.which("busybox")
D, P = OUT + "/bsplayer", OUT + "/parts"
BOOT, RECO = P + "/KERNEL", P + "/RECOVERY"
subprocess.check_call([os.environ.get("CC", "cc"), "-Wall", "-Wextra", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                       "-o", OUT + "/mkboot", B + "/src/mkboot.c", "-lz"])
os.environ["ASAN_OPTIONS"] = "detect_leaks=0"


def image(files, kernel):
    """a start image like the phone's, with nothing of the phone in it"""
    rd, ino = b"", 1
    for name, mode, body in files + [("TRAILER!!!", 0, b"")]:
        h = "070701" + "".join("%08x" % v for v in (ino, mode, 0, 0, 1, 0, len(body), 0, 0, 0, 0, len(name) + 1, 0))
        e = h.encode() + name.encode() + b"\0"
        rd += e + b"\0" * (-len(e) % 4) + body + b"\0" * (-len(body) % 4)
        ino += 1
    rd = gzip.compress(rd)
    h = bytearray(PAGE)
    h[:8] = b"ANDROID!"
    h[8:40] = struct.pack("<8I", len(kernel), 0xA2008000, len(rd), 0xA3000000, 0, 0, 0xA2000100, PAGE)
    pad = lambda x: x + b"\0" * (-len(x) % PAGE)
    return (bytes(h) + pad(kernel) + pad(rd)).ljust(SIZE, b"\0")


RC = b"""import /init.usb.rc
import /init.${ro.zygote}.rc

on boot
    start zygote
    start surfaceflinger
    start rild

service surfaceflinger /system/bin/surfaceflinger
    class core
    onrestart restart zygote

service rild /system/bin/rild
    class main
    onrestart restart keystore
"""
kernel = bytes(range(256)) * 9000
android = image([("init.rc", 0o100750, RC), ("init.capri_ss_baffin.rc", 0o100750, b"service media /x\n    class main\n"),
                 ("init.zygote32.rc", 0o100750, b"service zygote /x\n"), ("sbin", 0o40750, b"")], kernel)
recovery = image([("init.rc", 0o100750, b"on boot\n"), ("sbin", 0o40750, b""), ("sbin/recovery", 0o100750, b"x")], kernel[::-1])
open(BOOT, "wb").write(android), open(RECO, "wb").write(recovery)
kind = lambda p: sh([OUT + "/mkboot", "info", p])[1].strip()


def package(ver, player="exit 0", drop=None, board="gti9082"):
    r = OUT + "/pk/root"
    shutil.rmtree(OUT + "/pk", ignore_errors=True)
    for d in ("usr/bin", "usr/lib/tinymusic/boot", "bin", "sbin", "etc", "data"):
        os.makedirs(r + "/" + d)
    shutil.copy(BB, r + "/bin/busybox"), shutil.copy(OUT + "/mkboot", r + "/sbin/mkboot")
    for n in ("init.bsplayer.rc", "bsp-start"):
        shutil.copy(B + "/boot/" + n, r + "/usr/lib/tinymusic/boot/" + n)
    shutil.copy(B + "/rootfs-overlay/usr/lib/tinymusic/sysinstall", r + "/usr/lib/tinymusic/sysinstall")
    for n, t in {"usr/bin/tinymusic": "x", "sbin/bsp-tool": "tool", "sbin/bsp-phone": "x", "etc/bsplayer-board": board,
                 "etc/bsplayer-release": ver, "usr/lib/tinymusic/start": 'echo %s >> "$BSP_DIR/ran"\n%s' % (ver, player)}.items():
        open(r + "/" + n, "w").write(t + "\n")
        os.chmod(r + "/" + n, 0o755)
    if drop:
        os.remove(r + "/" + drop)
    f = OUT + "/%s.tar.gz" % ver
    with tarfile.open(f, "w:gz") as t:
        t.add(r, "root")
    return f, hashlib.sha256(open(f, "rb").read()).hexdigest()


E = dict(BSP_TEST="1", BSP_DIR=D, BSP_PARTS=P, BSP_BUSYBOX=BB)
inst = lambda *a: sh([BB, "sh", B + "/rootfs-overlay/usr/lib/tinymusic/sysinstall", *a], **E)

# bsp-tool for bsp-start: writes down what it was asked
open(OUT + "/tool", "w").write('#!/bin/sh\n[ "$1" = held ] && { [ -e %s/held ]; exit; }\necho "$*" >> %s/asked\n' % (OUT, OUT))
os.chmod(OUT + "/tool", 0o755)
# so early SELinux does not let it delete programs (only "start" may), waiting takes no time in the test, and "reboot -f" must never reach this computer
open(OUT + "/bb", "w").write('#!/bin/sh\ncase "$1 $2" in "rm -r"*) echo "$*" >> %s/deleted; exit 1 ;; "sleep 30") exit 1 ;; sleep*) exec %s sleep 0.01 ;; reboot*) exit 0 ;; esac\nexec %s "$@"\n' % (OUT, BB, BB))
os.chmod(OUT + "/bb", 0o755)


def start(n=1):
    """the phone starts (or the player ended and init starts it again)"""
    for f in ("ran", "../asked"):
        if os.path.exists(D + "/" + f):
            os.remove(D + "/" + f)
    for _ in range(n):
        r, o = sh([BB, "sh", B + "/boot/bsp-start"], BSP_DIR=D, BSP_SYS=OUT + "/system", BSP_BUSYBOX=OUT + "/bb", BSP_TOOL=OUT + "/tool", BSP_KMSG=OUT + "/kmsg")
    return (text(D + "/ran") or "").split(), text(OUT + "/asked")


# ---- things that must not change anything
f, s = package("1.0.0")
r, o = inst("install", f, "0" * 64)
ck("damaged package refused", r and "err" in o and open(BOOT, "rb").read() == android, o)
r, o = inst("install", package("1.0.1", drop="sbin/bsp-tool")[0])
ck("package with a file missing refused", r and "not complete" in o and kind(BOOT) == "android" and kind(RECO) == "recovery", o)
r, o = inst("install", package("1.0.2", board="rpi3b")[0])
ck("package of another board refused", r and "not for" in o and kind(BOOT) == "android", o)

# ---- first installation
f, s = package("1.0.0")
r, o = inst("install", f, s)
ck("first installation", r == 0 and o.strip().split("\n")[-1].startswith("ok BSPlayer 1.0.0"), o)
mode = lambda p: os.stat(D + "/" + p).st_mode & 0o777
ck("other users get through to their own folders", mode("root.new") == 0o755 and mode("data") == 0o711 and mode("boot") == 0o700, oct(mode("root.new")))
ck("start partition is BSPlayer's", kind(BOOT).startswith("bsplayer"), kind(BOOT))
ck("recovery partition is the phone's Android, byte for byte", open(RECO, "rb").read() == android)
ck("the old recovery is kept", open(D + "/boot/recovery.img", "rb").read() == recovery)
img = open(BOOT, "rb").read()
ck("the kernel is unchanged", img[PAGE:PAGE + len(kernel)] == kernel)
rd = gzip.decompress(img[PAGE + (len(kernel) + PAGE - 1) // PAGE * PAGE:][:struct.unpack("<I", img[16:20])[0]])
ck("Android's interface is out, its modem service is in", b"surfaceflinger" not in rd and b"zygote" not in rd and b"service rild" in rd and
   b"import /init.bsplayer.rc" in rd and b"keystore" not in rd)
ran, asked = start()
ck("it starts", ran == ["1.0.0"] and not asked, (ran, asked))

# ---- from a version before 1.16: everything of the user was inside the version's folder
for n in ("tinymusic", "wifi"):
    os.makedirs(D + "/root/data/" + n)
    open(D + "/root/data/" + n + "/old", "w").write(n)
inst("install", *package("1.0.5"))
ran, _ = start()
ck("settings and networks of old versions move", ran == ["1.0.5"] and text(D + "/data/tinymusic/old") == "tinymusic" and text(D + "/data/wifi/old") == "wifi")
inst("install", *package("1.0.0"))
start()

# ---- an update
os.makedirs(D + "/data/tinymusic", exist_ok=True)
open(D + "/data/tinymusic/mine", "w").write("keep me")
before = os.stat(BOOT).st_mtime_ns
r, o = inst("install", *package("1.1.0"))
ck("update", r == 0 and os.path.exists(D + "/root.new/.ready") and text(D + "/root/etc/bsplayer-release") == "1.0.0", o)
ck("an update leaves the start partition alone", os.stat(BOOT).st_mtime_ns == before)
ran, _ = start()
ck("the next start uses it", ran == ["1.1.0"] and text(D + "/root.old/etc/bsplayer-release") == "1.0.0", ran)
ck("settings stay", text(D + "/data/tinymusic/mine") == "keep me")

inst("install", *package("1.1.1"))
start()
ck("one version before is kept, whole", sorted(os.listdir(D + "/root.old")) == sorted(os.listdir(D + "/root")) and
   text(D + "/root.old/etc/bsplayer-release") == "1.1.0" and [x for x in os.listdir(D) if x.startswith("trash.")], os.listdir(D))
inst("install", *package("1.1.0"))
start()

# ---- an update that does not run
inst("install", *package("1.2.0", "exit 1"))
ran, asked = start(5)
ck("5 short runs: the version before is asked for", ran == ["1.2.0"] * 5 and asked == "setprop sys.powerctl reboot", (ran, asked))
ran, _ = start()
ck("and runs after the restart", ran == ["1.1.0"] and not os.path.exists(D + "/rollback"), ran)
ck("settings stay again", text(D + "/data/tinymusic/mine") == "keep me")
ran, asked = start(4)
ck("no version before is left: Android", len(ran) == 4 and asked == "android", (ran, asked))

# ---- the power goes away in the middle
inst("install", *package("1.3.0"))
shutil.move(D + "/root", D + "/root.old")  # bsp-start got this far
ran, _ = start()
ck("power cut while switching: the new version runs", ran == ["1.3.0"] and text(D + "/root.old/etc/bsplayer-release") == "1.1.0", ran)
inst("install", *package("1.4.0"))
os.remove(D + "/root.new/.ready")  # not complete
ran, _ = start()
ck("power cut while installing: the old version runs", ran == ["1.3.0"], ran)
shutil.rmtree(D + "/root.old")
shutil.move(D + "/root", D + "/root.old")
ran, _ = start()
ck("only the version before is there: it runs", ran == ["1.3.0"], ran)
open(OUT + "/held", "w").close()
ran, asked = start()
ck("both volume keys at the start: Android", "android" in (asked or ""), (ran, asked))
os.remove(OUT + "/held")

# ---- the start partition was overwritten (Android restored over it)
open(BOOT, "wb").write(android)
r, o = inst("install", *package("1.5.0"))
ck("installing again repairs the start partition", r == 0 and kind(BOOT).startswith("bsplayer") and open(RECO, "rb").read() == android, o)
start()
os.mkdir(D + "/lock")
r, o = inst("install", *package("1.6.0"))
ck("only one installation at a time", r and "another" in o, o)
os.rmdir(D + "/lock")

# ---- over the air
web, ph = OUT + "/web", OUT + "/phone"
os.makedirs(web), os.makedirs(ph + "/data/tinymusic"), os.makedirs(ph + "/etc/ssl")


class H(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *a):
        pass


srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), functools.partial(H, directory=web))
threading.Thread(target=srv.serve_forever, daemon=True).start()
open(ph + "/data/tinymusic/update-url", "w").write("http://127.0.0.1:%d" % srv.server_port)
open(ph + "/etc/bsplayer-release", "w").write("1.9.0\n"), open(ph + "/etc/ssl/cert.pem", "w").close()
up = lambda op: (sh([BB, "sh", B + "/rootfs-overlay/usr/lib/tinymusic/sysupdate", op], BSP_ROOT=ph), text(ph + "/run/tinymusic/sysupdate"))[1]


def publish(ver, sha=None):
    f, s = package(ver)
    shutil.copy(f, web)
    open(web + "/GT-I9082-update.txt", "w").write("version=%s\nfile=%s\nsize=%d\nsha256=%s\n" % (ver, os.path.basename(f), os.path.getsize(f), sha or s))


ck("over the air: nothing published", up("check") == "none")
publish("1.9.0")
ck("over the air: the same version", up("check") == "none")
publish("1.8.9")
ck("over the air: an older one is not offered", up("check") == "none")
publish("1.10.0")
ck("over the air: 1.10.0 is newer than 1.9.0", (up("check") or "").startswith("new 1.10.0 "))
up("install")
ck("over the air: fetched and checked", os.path.exists(ph + "/data/tinymusic/update/1.10.0.tar.gz"), up("check"))
publish("1.10.1", "0" * 64)
ck("over the air: a changed package is refused", "damaged" in (up("install") or "") and not os.path.exists(ph + "/data/tinymusic/update/1.10.1.tar.gz"))
open(web + "/GT-I9082-update.txt", "w").write("version=$(touch x)\nfile=../../etc/passwd\nsize=1\nsha256=%s\n" % ("0" * 64))
ck("over the air: a strange list is refused", "not right" in (up("check") or ""))
srv.shutdown()
srv.server_close()
ck("over the air: no connection", "No connection" in (up("check") or ""))

# ---- the Windows file: Android's own rm asks about files of root, and nobody answers
cmd = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../br2-external/board/gti9082/windows/BSPlayer-GT-I9082.cmd"), encoding="utf-8").read()
asks = [x.strip() for x in cmd.splitlines() if re.search(r'(?:"|; )rm (?!-r?f )', x)]
ck("Windows file: no rm that asks", "rm -rf %T%" in cmd and not asks, asks)

# ---- away with it
r, o = inst("remove")
ck("removed: both partitions are as they were", r == 0 and open(BOOT, "rb").read() == android and open(RECO, "rb").read() == recovery, o)

# ---- Android deleted for good
sysd, data = OUT + "/system", OUT + "/data"
keep = [sysd + "/lib/libril.so", sysd + "/bin/rild", sysd + "/fonts/a.ttf", sysd + "/usr/share/zoneinfo/tz", data + "/media/0/Music/song.mp3", data + "/media/0/DCIM/p.jpg",
        data + "/misc/adb/adb_keys", data + "/misc/bluetooth/x", data + "/property/p", data + "/gps/x", data + "/system/entropy.dat", data + "/local/x"]
gone = [sysd + "/app/Mms/Mms.apk", sysd + "/priv-app/Phonesky/a.apk", sysd + "/framework/framework.jar", data + "/app/x-1/base.apk", data + "/data/com.x/databases/sms.db",
        data + "/dalvik-cache/arm/a.dex", data + "/system/packages.xml", data + "/system/users/0/a", data + "/misc/keystore/user_0/k", data + "/system/gesture.key", data + "/user/10/com.x/a", data + "/media/0/Android/data/x"]
for f in keep + gone:
    os.makedirs(os.path.dirname(f), exist_ok=True)
    open(f, "w").write("x")
os.symlink(data + "/data", data + "/user/0")
E.update(BSP_SYS=sysd, BSP_DATA=data)
inst("install", *package("1.5.0"))
start()
f16, s16 = package("1.6.0")
before = open(RECO, "rb").read()
untouched = lambda: all(map(os.path.exists, keep + gone)) and open(RECO, "rb").read() == before and not os.path.exists(D + "/no-android")
r, o = inst("clean", f16, s16)
ck("not with another version's package", r and "not the version that runs" in o and untouched(), o)
inst("install", f16, s16)
r, o = inst("clean", f16, s16)
ck("not while an update waits", r and "restart" in o and untouched(), o)
start()
r, o = inst("clean", f16, "0" * 64)
ck("not with a damaged package", r and "damaged" in o and untouched(), o)
r, o = inst("clean", f16, s16)
ck("Android is deleted", r == 0 and o.strip().split("\n")[-1].startswith("ok Android is removed") and not any(map(os.path.exists, gone)), o)
ck("drivers, adb keys and the user's files stay", all(map(os.path.exists, keep)), [f for f in keep if not os.path.exists(f)])
ck("the link of the first user stays", os.path.islink(data + "/user/0") and not os.path.exists(D + "/lock"))
ck("both partitions start BSPlayer", kind(BOOT) == kind(RECO) and kind(BOOT).startswith("bsplayer"), (kind(BOOT), kind(RECO)))
ck("installers from before do not find Android's start image", not os.path.exists(D + "/boot/android.img") and os.path.exists(D + "/boot/phone.img"))
r, o = inst("remove")
ck("BSPlayer cannot be removed any more", r and kind(BOOT).startswith("bsplayer"), o)
r, o = inst("clean", f16, s16)
ck("deleting twice does no harm", r == 0 and all(map(os.path.exists, keep)), o)
r, o = inst("install", *package("1.7.0"))
ran, _ = start()
ck("updates go on without Android, which is not written back", r == 0 and ran == ["1.7.0"] and kind(RECO).startswith("bsplayer"), (o, ran))
open(BOOT, "r+b").write(b"\0" * 4096)
r, o = inst("install", *package("1.7.0"))
ck("a damaged start partition is repaired", r == 0 and kind(BOOT).startswith("bsplayer"), o)
start()
shutil.rmtree(D + "/root"), shutil.rmtree(D + "/root.old", ignore_errors=True)
ran, asked = start()
ck("no version left: the rescue version is unpacked and runs", ran == ["1.6.0"] and not asked, (ran, asked))
ck("it is there only once, and settings stay", os.path.exists(D + "/rescued") and text(D + "/data/tinymusic/mine") == "keep me")
os.remove(D + "/rescued")  # it ran for 30 seconds
inst("install", *package("1.8.0", "exit 1"))
start(5), start()  # back to the version before
shutil.rmtree(D + "/root.old", ignore_errors=True)
inst("install", *package("1.8.1", "exit 1"))
start()
shutil.rmtree(D + "/root.old")
ran, asked = start(4)
ck("a version that does not run, none before it: the rescue version, never Android", ran == ["1.8.1"] * 4 + ["1.6.0"] * (len(ran) - 4) and "android" not in (asked or ""), (ran, asked))
ran, asked = start()
ck("and it runs", ran == ["1.6.0"] and not asked, (ran, asked))
shutil.rmtree(D + "/root")
ran, asked = start()
ck("the rescue version did not run either: the phone waits for a PC", not ran and not asked and os.path.exists(D + "/rescue.tar.gz"), (ran, asked))
os.remove(D + "/rescued")
open(OUT + "/held", "w").close()
ran, asked = start()
ck("both volume keys at the start: the rescue version", ran == ["1.6.0"] and not asked, (ran, asked))
ran, asked = start()
ck("the keys still held: it goes on with that version", ran == ["1.6.0"] and not asked, (ran, asked))
os.remove(OUT + "/held"), os.remove(D + "/rescued")
whole = open(D + "/rescue.tar.gz", "rb").read()
open(D + "/rescue.tar.gz", "wb").write(whole[:-900])
open(D + "/rescue-now", "w").close()
open(D + "/root/usr/lib/tinymusic/start", "w").write("exit 1\n")
start(), start(5)
ck("a damaged rescue version: no restart without end", not os.path.exists(D + "/rescue-now") and "reboot" not in (text(OUT + "/asked") or ""), text(OUT + "/asked"))
open(D + "/rescue.tar.gz", "wb").write(whole)
shutil.move(D, D + ".lost"), os.makedirs(D)
ran, asked = start()
ck("the whole folder lost: waits for a PC", not ran and not asked, (ran, asked))
shutil.rmtree(D), shutil.move(D + ".lost", D)

ck("the early start deletes no folder", not os.path.exists(OUT + "/deleted"), text(OUT + "/deleted"))
sys.exit(1 if bad else 0)
