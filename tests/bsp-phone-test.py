#!/usr/bin/env python3
"""The phone service (br2-external/board/gti9082/src/bsp-phone.c) against a made-up modem:
calls, messages, keys and codes, without a phone.   bsp-phone-test.py PROGRAM"""
import os, select, socket, struct, subprocess, sys, tempfile, time

D = tempfile.mkdtemp()
bad = 0


def check(name, ok, got=""):
    global bad
    print(f"phone service: {name}: {'ok' if ok else 'FAILED ' + repr(got)}")
    bad += not ok


def ps(s):
    if s is None:
        return struct.pack("<i", -1)
    b = s.encode("utf-16-le") + b"\0\0"
    return struct.pack("<i", len(s)) + b + b"\0" * (-len(b) % 4)


def gs(b, p):
    n = struct.unpack_from("<i", b, p)[0]
    if n < 0:
        return None, p + 4
    return b[p + 4:p + 4 + 2 * n].decode("utf-16-le"), p + 4 + ((2 * n + 2 + 3) & ~3)


class Modem:
    """Android's modem service, as far as bsp-phone talks to it"""

    def __init__(s, name, card):
        s.card, s.calls, s.got, s.c, s.buf = card, [], [], None, b""
        s.fail, s.reg, s.up, s.datasim, s.radio, s.later = {}, "1", 0, None, 1, []
        s.start, s.imsi, s.hold = 10, "404550123456789", None
        s.l = socket.socket(socket.AF_UNIX)
        s.l.bind(f"{D}/{name}")
        s.l.listen(1)

    def send(s, b):
        # in two pieces: the reader has to put them together
        m = struct.pack(">I", len(b)) + b
        s.c.sendall(m[:7])
        s.c.sendall(m[7:])

    def dcall(s):
        return struct.pack("<4i", 0, -1, 1, 2) + ps("IP") + ps("rmnet0") + ps("10.20.30.40/32") + ps("10.0.0.1 10.0.0.2") + ps("10.20.30.41")

    def news(s, what, data=b""):
        s.send(struct.pack("<ii", 1, what) + data)

    def reply(s, req, a):
        i = lambda *v: struct.pack(f"<{len(v)}i", *v)
        if req == 1:
            return i(s.card, 0, 0, -1, -1, 1) + i(2, 5 if s.card else 0, 0) + ps(None) * 2 + i(0, 0, 0) if s.card else i(0, 0, -1, -1, -1, 0)
        if req == 9:
            r = i(len(s.calls))
            for st, idx, mt, num in s.calls:
                r += i(st, idx, 145 if num.startswith("+") else 129, 0, mt, 0, 1, 0, 0) + ps(num) + i(0) + ps(None) + i(0, 0)
            return r
        if req == 10:
            s.calls = [(2, 1, 0, gs(a, 0)[0])]
        elif req == 12:
            s.calls = [c for c in s.calls if c[1] != struct.unpack_from("<2i", a)[1]]
        elif req == 17:
            s.calls = []
        elif req == 40:
            s.calls = [(0,) + c[1:] for c in s.calls]
        elif req == 15:
            s.calls = [({0: 1, 1: 0}.get(c[0], c[0]),) + c[1:] for c in s.calls]
        elif req == 18:
            return i(1, 17)
        elif req == 19:
            return i(9, 0, -1, -1, -1, -1, -1)
        elif req == 20:
            return i(4) + ps(s.reg if s.card else "2") + ps("00A1") + ps("0000BEEF") + ps("3")
        elif req == 22:
            return i(3) + ps("BSNL Mobile" if s.card else "") + ps("BSNL") + ps("40455")
        elif req == 11:
            return ps(s.imsi)
        elif req == 21:
            return i(4) + ps(s.reg if s.datasim == b"BRCM\x000" else "0") + ps("00A1") + ps("0000BEEF") + ps("3")
        elif req == 27:
            p, v = 4, []
            for _ in range(7):
                t, p = gs(a, p)
                v.append(t)
            s.asked_data = v
            if v[2] != "internet.good":
                return i(6, 1, 33, -1, 0, 0) + ps("IP") + ps("") * 4
            s.up = 1
            return i(6, 1) + s.dcall()
        elif req == 23:
            s.radio = struct.unpack_from("<2i", a)[1]
            s.later.append((1000, struct.pack("<i", 10 if s.radio else 0)))
        elif req == 59: # which card has data: taken only while the radio is off
            s.datasim = a[4:10] if not s.radio and struct.unpack_from("<i", a)[0] == 6 else s.datasim
        elif req == 57:
            return i(6, s.up) + (s.dcall() if s.up else b"")
        elif req == 25:
            return i(7) + ps(None) + i(0)
        return b""

    def read(s):
        if s.c is None:
            s.c = s.l.accept()[0]
            s.news(1000, struct.pack("<i", s.start))
            return
        s.buf += s.c.recv(65536)
        while len(s.buf) >= 4:
            n = struct.unpack(">I", s.buf[:4])[0]
            if len(s.buf) < 4 + n:
                break
            b, s.buf = s.buf[4:4 + n], s.buf[4 + n:]
            req, ser = struct.unpack_from("<2i", b)
            s.got.append((req, b[8:]))
            e = s.fail.pop(req, 0) or (9 if req == 27 and s.datasim != b"BRCM\x000" else 0)
            r = struct.pack("<3i", 0, ser, e) + (b"" if e else s.reply(req, b[8:]))
            if req == 27 and s.hold is not None: # the network takes its time
                s.hold.append(r)
                continue
            s.send(r)
            while s.later:
                s.news(*s.later.pop())


m0, m1 = Modem("rild", 1), Modem("rild1", 0)
open(f"{D}/apns", "w").write("""<?xml version="1.0"?><apns version="8">
<!-- <apn carrier="x" mcc="404" mnc="55" apn="commented.out" type="default"/> -->
<apn carrier="A MMS" mcc="404" mnc="55" apn="mms.only" type="mms" />
<apn carrier="B" mcc="404" mnc="550" apn="other.network" type="default"/>
<apn carrier="C old" mcc="404" mnc="55" apn="internet.old" type="default,supl" />
<apn carrier="D" mcc="404"
     mnc="55" apn="internet.good" user="u1" password="p1" authtype="1" type="default" /></apns>""")
HEAD = "Iface\tDestination\tGateway\n"
open(f"{D}/route", "w").write(HEAD + "wlan0\t00000000\t0101A8C0\n")
open(f"{D}/mobile", "w").write(f'#!/bin/sh\necho "$@" >> {D}/mobile.log\n')
os.chmod(f"{D}/mobile", 0o755)
os.makedirs(f"{D}/net/wlan0")


def wlan(state):
    open(f"{D}/net/wlan0/operstate", "w").write(state + "\n")


wlan("up")
args = [sys.argv[1], "--net", f"{D}/net", "--settings", f"{D}/settings", "--apns", f"{D}/apns", "--route", f"{D}/route", "--root", "", "--mobile", f"{D}/mobile", "--dir", D, "--sock", f"{D}/s", "--spool", f"{D}/spool", "--ctl", f"{D}/none"]
err = open(f"{D}/err", "w")
p = subprocess.Popen(args, stderr=err)
cl, lines, cbuf = None, [], b""


def turn(t):
    global cl, cbuf
    end = time.monotonic() + t
    while time.monotonic() < end:
        if cl is None and os.path.exists(f"{D}/s"):
            try:
                cl = socket.socket(socket.AF_UNIX)
                cl.connect(f"{D}/s")
            except OSError:
                cl = None
        fds = [m.c or m.l for m in (m0, m1)] + ([cl] if cl else [])
        for f in select.select(fds, [], [], 0.02)[0]:
            if f is cl:
                cbuf += cl.recv(65536)
                *new, cbuf = cbuf.split(b"\n")
                lines.extend(x.decode() for x in new)
            else:
                (m0 if f in (m0.c, m0.l) else m1).read()


def want(start, t=3.0):
    """waits for a line that begins like this; takes the lines up to it"""
    end = time.monotonic() + t
    while time.monotonic() < end:
        for k, l in enumerate(lines):
            if l.startswith(start):
                del lines[:k + 1]
                return l
        turn(0.05)
    return None


def cmd(*a):
    cl.sendall(("\t".join(map(str, a)) + "\n").encode())
    turn(0.15)


def asked(req):
    return [a for r, a in m0.got if r == req]


end = time.monotonic() + 5
while cl is None and time.monotonic() < end:
    turn(0.1)
turn(1.0)
s0 = [l for l in lines if l.startswith("sim\t0")]
check("SIM, network and signal", s0 and s0[-1] == "sim\t0\t1\t1\t1\t3\t-95\tBSNL Mobile", s0[-1:])
s1 = [l for l in lines if l.startswith("sim\t1")]
check("no card in slot 2", s1 and s1[-1].split("\t")[3] == "0", s1[-1:])
lines.clear()

cmd("dial", 0, "+919876500001")
check("number dialed", asked(10) and gs(asked(10)[0], 0)[0] == "+919876500001")
check("dialing is shown", want("call\t0\t1\t2\t0\t+919876500001") is not None, lines)
for st, nm in ((3, "ringing there"), (0, "answered")):
    m0.calls = [(st, 1, 0, "+919876500001")]
    m0.news(1001)
    check(nm, want(f"call\t0\t1\t{st}\t0") is not None, lines)
cmd("dtmf", 0, "5")
check("key tone", asked(24) and gs(asked(24)[0], 0)[0] == "5")
cmd("mute", 1)
check("microphone off", asked(53) and struct.unpack_from("<2i", asked(53)[-1])[1] == 1)
cmd("swap", 0)
check("hold", want("call\t0\t1\t1\t0") is not None, lines)
cmd("hangup", 0, 1)
check("hung up", want("calls\t0") is not None, lines)
check("reason of the end", want("fail\t17") is not None, lines)

m0.calls = [(4, 2, 1, "9876500002")]
m0.news(1018)
check("somebody calls", want("call\t0\t2\t4\t1\t9876500002") is not None, lines)
cmd("answer", 0)
check("call answered", want("call\t0\t2\t0\t1") is not None, lines)
m0.calls = []
m0.news(1001)
check("the other side hung up", want("calls\t0") is not None, lines)
m0.fail[10] = 2
cmd("dial", 0, "123456")
check("refused call is told", want("note\tThe call could not be started") is not None, lines)
n = len(asked(10))
cmd("dial", 0, "12;rm -rf")
check("nonsense is not dialed", len(asked(10)) == n)
m0.calls = []
m0.news(1001)
turn(0.2)
lines.clear()

# 3GPP 23.040: "hellohello" from +31641600986, and the same acknowledged only once it is on the disk
pdu = "07911326040000F0040B911346610089F60000208062917314080CC8F71D14969741F977FD07"
m0.news(1003, ps(pdu))
l = want("sms\t")
check("message in", l and l.split("\t")[4:] == ["+31641600986", "How are you?"], l)
check("message acknowledged", asked(37) and struct.unpack("<3i", asked(37)[-1])[:2] == (2, 1))
check("message kept until the player has it", pdu in open(f"{D}/spool").read())
cl.close()  # the player ends before it could take it
cl, cbuf = None, b""
lines.clear()
l = want("sms\t", 5)
check("message again for the next player", l and l.endswith("How are you?"), l)
cmd("got", l.split("\t")[1] if l else 0)
check("message not kept longer", pdu not in open(f"{D}/spool").read())

cmd("sms", 7, 0, "+919876500001", "Hello")
check("message out", want("sent\t7\t1") is not None, lines)
a = asked(25)[-1]
q = gs(a, 4 + 4)[0]
check("its contents", q is not None and q.upper().endswith("05C8329BFD06"), q)
n = len(asked(25))
cmd("sms", 8, 0, "+919876500001", "नमस्ते " * 20)
check("long Hindi message in parts", len(asked(25)) - n == 3 and want("sent\t8\t1") is not None, len(asked(25)) - n)
m0.fail[25] = 2
cmd("sms", 9, 0, "+919876500001", "Hello")
l = want("sent\t9\t0")
check("failed message is told", l is not None, lines)
cmd("ussd", 0, "*123#")
check("code sent", asked(29) and gs(asked(29)[0], 0)[0] == "*123#")
m0.news(1006, struct.pack("<i", 2) + ps("0") + ps("Balance\nRs 10"))
l = want("ussd\t")
check("answer to the code", l == "ussd\t0\tBalance\\nRs 10", l)

cmd("screen", 0)
check("the modem knows that the screen is off", asked(61) and struct.unpack("<2i", asked(61)[-1]) == (1, 0))
cmd("screen", 1)
check("and on again", struct.unpack("<2i", asked(61)[-1]) == (1, 1))

# mobile data
def mob():
    return open(f"{D}/mobile.log").read().splitlines() if os.path.exists(f"{D}/mobile.log") else []


lines.clear()
turn(1.2)
check("no data unless switched on", not asked(27) and not asked(11))
cmd("data", 1, 0, 0)
check("not while Wi-Fi is there", want("data\t0\t1\t3G\t\tWi-Fi is used", 9) is not None and not asked(27), lines)
wlan("dormant")  # out of reach: its address and its way stay
check("connected when Wi-Fi is out of reach", want("data\t0\t3\t3G\tinternet.good", 50) is not None, lines)
check("the list's access points, one after the other", [gs(a, gs(a, gs(a, 4)[1])[1])[0] for a in asked(27)] == ["internet.old", "internet.good"])
check("the radio off, the card for data, the radio on", [(r, a[4:8] if r == 23 else a[4:10]) for r, a in m0.got if r in (23, 59)][-3:] == [(23, b"\0" * 4), (59, b"BRCM\x000"), (23, b"\1\0\0\0")], [x for x in m0.got if x[0] in (23, 59)])
check("user name, password and kind", m0.asked_data[2:] == ["internet.good", "u1", "p1", "1", "IP"], m0.asked_data)
check("address and name servers", mob() == ["up rmnet0 10.20.30.40/32 10.0.0.1 10.0.0.2"], mob())
m0.up = 0
m0.news(1010, struct.pack("<2i", 6, 0))
check("ended by the network", want("data\t0\t1\t3G", 3) is not None and mob()[-1] == "down rmnet0", lines)
check("and connected again", want("data\t0\t3", 8) is not None, lines)
m0.reg = "5"
m0.news(1002)
check("off when roaming", want("data\t0\t1\t3G\tinternet.good\tOff abroad", 4) is not None and asked(41) and gs(asked(41)[-1], 4)[0] == "1", lines)
cmd("data", 1, 1, 0)
check("roaming allowed", want("data\t0\t3", 5) is not None, lines)
m0.reg = "1"
wlan("up")
check("off a little after Wi-Fi comes", want("data\t0\t1\t3G\tinternet.good\tWi-Fi is used", 10) is not None, lines)
open(f"{D}/route", "w").write(HEAD)
cmd("apn", "typed.in", "", "")
check("an access point typed in", want("data\t0\t1\t3G\ttyped.in\tThe access point name is not right", 10) is not None, lines)
cmd("data", 0, 0, 0)
check("switched off", want("data\t0\t0", 3) is not None, lines)
n = len(asked(27))
turn(1.5)
check("stays off", len(asked(27)) == n)

# answers that come when nobody waits for them any more
m0.hold, n, k = [], len(asked(41)), len(mob())
cmd("apn", "internet.good", "u1", "p1")
cmd("data", 1, 1, 0)
check("connecting", want("data\t0\t2", 5) is not None, lines)
cmd("data", 0, 1, 0)
check("switched off while connecting", want("data\t0\t0", 3) is not None and len(m0.hold) == 1, lines)
m0.send(m0.hold.pop())
turn(0.3)
check("the late connection is closed", len(asked(41)) == n + 1 and gs(asked(41)[-1], 4)[0] == "1" and len(mob()) == k, asked(41)[n:])
cmd("data", 1, 1, 0)
want("data\t0\t2", 5)
cmd("apn", "typed.in", "", "")
check("another access point while connecting", want("data\t0\t2\t3G\ttyped.in", 5) is not None and len(m0.hold) == 2, lines)
m0.send(m0.hold.pop(0))
turn(0.3)
check("the answer to the first one is not taken for it", len(asked(41)) == n + 2 and len(mob()) == k, mob()[k:])
m0.send(m0.hold.pop(0))
check("its own one is", want("data\t0\t1\t3G\ttyped.in\tThe access point name is not right", 3) is not None, lines)
m0.hold = None
e = open(f"{D}/err").read()
check("the card's number is not in the log", "0123456789" not in e and "40455" not in e)

m0.c.close()  # the modem service restarts
m0.c = None
l = want("sim\t0\t-1")
check("modem gone is told", l is not None, lines)
l = want("sim\t0\t1\t1\t1", 6)
check("and found again", l is not None, lines)
check("still running", p.poll() is None)


def again(settings, start):
    global p, cl, cbuf
    p.terminate()
    p.wait()
    for m in (m0, m1):
        if m.c:
            m.c.close()
        m.c, m.buf, m.got, m.start, m.up, m.datasim, m.radio = None, b"", [], start, 0, None, start == 10
    cl.close()
    cl, cbuf = None, b""
    lines.clear()
    open(f"{D}/settings", "w").write(settings)
    os.unlink(f"{D}/s")
    p = subprocess.Popen(args, stderr=err)
    end = time.monotonic() + 5
    while cl is None and time.monotonic() < end:
        turn(0.1)
    turn(1.0)


# airplane mode from the player's settings, before the player has said anything
power = lambda m: [struct.unpack_from("<2i", a)[1] for r, a in m.got if r == 23]
again("volume=70\nairplane=1\napn=\n", 0)
check("airplane mode: the radio stays off", m0.c and m1.c and not power(m0) and not power(m1), power(m0))
cmd("radio", 1)
check("airplane mode ends", power(m0) == [1] and power(m1) == [1] and want("sim\t0\t1") is not None, lines)
cmd("radio", 1)
check("a radio that is on is left alone", power(m0) == [1], power(m0))

# a card without an entry in the list
m0.imsi = "310260123456789"
open(f"{D}/route", "w").write(HEAD)
cmd("data", 1, 0, 0)
check("no access point known", want("data\t0\t1\t3G\t\tNo access point known", 12) is not None, lines)
turn(6)
check("the card is asked only once", len(asked(11)) == 1, len(asked(11)))
m0.imsi = "404550123456789"

# two cards: the other one is chosen while the radio of the first is off for a moment
m1.card = 1
again("airplane=0\n", 0)
check("radios on at the start", power(m0) == [1] and power(m1) == [1], (power(m0), power(m1)))
cmd("data", 1, 0, 0)
end = time.monotonic() + 30
while power(m0)[-1:] != [0] and time.monotonic() < end:
    turn(0.05)
turn(0.2)
lines.clear()
m0.card = 0  # a card is not ready without its radio
m0.news(1019)
turn(0.3)
check("the card is not reported as gone", not [l for l in lines if l.startswith("sim\t0") and l.split("\t")[3] != "1"], lines)
m0.card = 1
cmd("data", 1, 0, 1)
check("the radio of the card before is on again", power(m0) == [1, 0, 1], power(m0))
turn(4)
check("and the other one was not touched", power(m0) == [1, 0, 1] and power(m1) == [1], (power(m0), power(m1)))

p.terminate()
p.wait()
e = open(f"{D}/err").read()
check("no memory errors", "ERROR" not in e and "runtime error" not in e, e[-1500:])
sys.exit(bad > 0)
