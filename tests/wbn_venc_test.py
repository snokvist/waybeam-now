#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""wbn_venc against a stand-in venc and hand-sent statements (no radio, no
camera): what only the process shows. Its rule is tests/venc_test.cpp.
Usage: wbn_venc_test.py <path to wbn_venc> [ctl]. ctl: venc has its control
socket; every check is the same, and none of it goes over HTTP."""
import http.server
import os
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse

venc = {"video0.bitrate": 6000, "outgoing.fec": False, "outgoing.max_payload_size": 3000,  # as someone left it
        "video0.fps": 94, "sensor.mode": -1}  # -1: venc picks the mode for the fps (its default)
# venc 0.94.0's IMX662 modes (index, width, height, min_fps, max_fps)
MODES = [(0, 1920, 1080, 30, 30), (1, 1920, 1080, 60, 60), (2, 1920, 1080, 90, 90), (3, 1920, 1080, 100, 100),
         (4, 1920, 1080, 95, 95), (5, 1920, 1080, 94, 94), (6, 1920, 1080, 50, 50)]
sets = []       # every /live/set query, in order; an /api/v1/set (D44's sensor mode) as "SET <query>"
stale = [5, 0.0]  # the running mode venc reports, and until when: a pin restarts venc, which reports the old one meanwhile
answering = True
refuse_fec = False  # venc refuses FEC writes (it does unless the stream is RTP over udp:// or unix://)
silent = set()  # /api/v1/get fields venc does not answer (a read that times out)
pick = [None]  # a Star6E venc's own mode: kept through a live video0.fps (None: the CV610's pick by rate)
drop_restart = [0]  # restarts whose answer venc drops (it reloads before it answers)
reads = {}  # /api/v1/get read times per field
saved = {}  # venc's saved config: a persisting /api/v1/set saves its whole running one, live values included


def running():
    if time.time() < stale[1]:
        return stale[0]
    if venc["sensor.mode"] >= 0:
        return venc["sensor.mode"]
    if pick[0] is not None:
        return pick[0]
    # venc's own pick: the slowest mode at or above the fps (CV610 select_by_rate)
    return min((m for m in MODES if m[4] >= venc["video0.fps"]), key=lambda m: m[4])[0]


def js(v):
    return "true" if v is True else "false" if v is False else str(v)


def answer(target):
    """venc's (status, body) for a request; None: it does not answer."""
    path, _, q = target.partition("?")
    if path == "/api/v1/get":
        reads.setdefault(q, []).append(time.time())
        if q in silent:
            return None
    code, body = 404, '{"ok":false,"error":{"code":"not_found","message":"unknown config field"}}'
    if not answering:
        code, body = 503, '{"ok":false,"error":{"code":"busy","message":"restarting"}}'
    elif path == "/api/v1/get" and q in venc:
        code, body = 200, '{"ok":true,"data":{"field":"%s","value":%s}}' % (q, js(venc[q]))
    elif path == "/api/v1/modes":
        ms = ",".join('{"index":%d,"width":%d,"height":%d,"min_fps":%d,"max_fps":%d,"desc":"m","selected":%s}' %
                      (m + (js(m[0] == running()),)) for m in MODES)
        # a second pad after it, as a Star6E lists: its mode 5 would hold 50
        code, body = 200, ('{"ok":true,"data":{"selected_pad":0,"selected_mode":%d,"pads":[{"pad":0,"modes":[%s]},'
                           '{"pad":1,"modes":[{"index":5,"width":1920,"height":1080,"min_fps":30,"max_fps":120}]}]}}' %
                           (running(), ms))
    elif path == "/api/v1/set" and q.startswith("sensor.mode="):
        sets.append("SET " + q)
        stale[:] = [running(), time.time() + 0.5]
        venc["sensor.mode"] = int(q.split("=")[1])
        saved.update(venc)
        code, body = 200, '{"ok":true,"data":{"reinit_pending":true}}'
    elif path == "/api/v1/set" and q.startswith("video0.fps="):  # a live field: saved, no restart
        sets.append("SET " + q)
        venc["video0.fps"] = int(q.split("=")[1])
        saved.update(venc)
        code, body = 200, '{"ok":true,"data":{"field":"video0.fps"}}'
    elif path == "/api/v1/restart":
        sets.append("RESTART")
        stale[:] = [running(), time.time() + (3.0 if drop_restart[0] else 1.5)]  # the old mode reported for a while after it
        if pick[0] is not None:  # a Star6E venc picks again from its saved rate (the IMX335 on .119)
            pick[0] = {50: 1, 100: 3}.get(venc["video0.fps"], pick[0])
        if drop_restart[0]:
            drop_restart[0] -= 1
            return None  # restarted, but no answer
        code, body = 200, '{"ok":true,"data":{"reinit":true}}'
    elif path == "/api/v1/live/set":
        pairs = urllib.parse.parse_qsl(q)
        if refuse_fec and any(k == "outgoing.fec" for k, _ in pairs):
            code, body = 400, '{"ok":false,"error":{"code":"invalid","message":"fec needs rtp"}}'
        elif pairs and all(k in venc for k, _ in pairs):
            sets.append(q)
            for k, v in pairs:
                venc[k] = v == "true" if isinstance(venc[k], bool) else int(v)
            code, body = 200, '{"ok":true,"data":{"applied":%d}}' % len(pairs)
    return code, body


http_gets = [0]


class Venc(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        http_gets[0] += 1
        a = answer(self.path)
        if a is None:
            return  # the connection closes with no answer
        self.send_response(a[0])
        self.send_header("Content-Type", "application/json")
        self.end_headers()
        self.wfile.write(a[1].encode())


def serve_ctl(path):
    """venc's control socket: "<status> <json>", a datagram each way."""
    s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    s.bind(path)

    def run():
        while True:
            req, peer = s.recvfrom(1024)
            a = answer(req.decode()) if peer else None
            try:
                if a:
                    s.sendto(b"%d %s" % (a[0], a[1].encode()), peer)
            except OSError:
                pass  # the client gave up
    threading.Thread(target=run, daemon=True).start()


fails = 0


def check(what, ok):
    global fails
    print(("ok   " if ok else "FAIL ") + what + ("" if ok else f": venc={venc} sets={sets}"))
    fails += not ok


def until(cond, s=3.0):
    end = time.time() + s
    while time.time() < end and not cond():
        time.sleep(0.02)
    return cond()


def main():
    global answering, refuse_fec
    srv = http.server.HTTPServer(("127.0.0.1", 0), Venc)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    name = "@wbn-venc-test-%d" % os.getpid()
    err = tempfile.TemporaryFile(mode="w+")
    state = tempfile.TemporaryDirectory()
    kept = os.path.join(state.name, "venc_mode")
    # venc's files under --root: its init script (a stand-in that notes its
    # start and the signals it got blocked: Python, since dash clears the
    # mask it inherits), pidfile and log; never the host's.
    root = tempfile.TemporaryDirectory()
    for d in ("etc/init.d", "var/run", "tmp"):
        os.makedirs(os.path.join(root.name, d))
    init = os.path.join(root.name, "etc/init.d/S95waybeam")
    started = os.path.join(root.name, "started")
    pidfile = os.path.join(root.name, "var/run/waybeam.pid")
    with open(init, "w") as f:
        f.write("#!%s\nimport sys\nwith open(%r, 'a') as f:\n"
                "    f.write([l for l in open('/proc/self/status') if l.startswith('SigBlk')][0] + sys.argv[1] + '\\n')\n" %
                (sys.executable, started))
    os.chmod(init, 0o755)

    ctl = "ctl" in sys.argv[2:]
    ctl_path = os.path.join(root.name, "var/run/waybeam.ctl")
    if ctl:
        serve_ctl(ctl_path)

    starts_of = [0]  # wbn_venc's own

    def start():
        starts_of[0] += 1
        return subprocess.Popen([sys.argv[1], "--fec-auto", "--fec-hold-s", "1", "--statement", name, "--venc",
                                 "127.0.0.1:%d" % srv.server_port, "--state", state.name, "--root", root.name],
                                stdout=subprocess.DEVNULL, stderr=err)
    p = start()

    def log_lines(word):
        err.seek(0)
        return sum(word in line for line in err)
    tx = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)

    def statement(up, cap):
        try:
            tx.sendto(struct.pack("<2sBBIII", b"WN", 1, up, cap, 0, 0), b"\0" + name[1:].encode())
        except OSError:
            pass  # not bound yet

    def statement_auto(up, cap, mode=3):  # version 2, auto's mode (D46): 3 AUTO 50, 4 AUTO 60
        try:
            tx.sendto(struct.pack("<2sBBIIIB", b"WN", 2, up, cap, 0, 0, mode), b"\0" + name[1:].encode())
        except OSError:
            pass

    def statement_auto60(up, cap):
        statement_auto(up, cap, 4)

    try:
        # No statement: no now_link, and venc is left alone.
        time.sleep(0.2)
        check("no statement: nothing written", not sets)
        # The first statement, the link down (a camera boots blind): the
        # standard payload, then FEC on in a write of its own; the bitrate left
        # as venc has it, since no cap has been stated.
        check("the first statement, down: the 8 mode's payload, then FEC on",
              until(lambda: statement(0, 0) or venc["outgoing.fec"] is True) and
              sets == ["outgoing.max_payload_size=1400", "outgoing.fec=true"])
        # Up in the 8 mode: the bitrate alone (FEC waits out its hold-off).
        check("the first cap: the bitrate, alone",
              until(lambda: statement(1, 8000) or venc["video0.bitrate"] == 8000) and sets[-1] == "video0.bitrate=8000" and
              venc["outgoing.fec"] is True)
        # venc away while a change is wanted: written once it answers again.
        # The retry's second runs beside the FEC hold-off, so FEC goes off with it.
        answering = False
        for _ in range(3):
            statement(1, 12000)
            time.sleep(0.05)
        check("venc away: nothing written", venc["video0.bitrate"] == 8000)
        answering = True
        check("venc back: the 12 mode's bitrate and payload; up for the hold-off: FEC off",
              until(lambda: statement(1, 12000) or venc["video0.bitrate"] == 12000 and venc["outgoing.fec"] is False) and
              venc["outgoing.max_payload_size"] == 2200)
        check("back to the 8 mode: its bitrate and payload, in one write",
              until(lambda: statement(1, 8000) or venc["video0.bitrate"] == 8000) and
              sets[-1] == "outgoing.max_payload_size=1400&video0.bitrate=8000")
        check("down: FEC on at once", until(lambda: statement(0, 0) or venc["outgoing.fec"] is True, 1.0))
        # venc refuses FEC: the bitrate and payload still go through, and a
        # refusal that repeats every retry is logged once.
        refuse_fec = True
        check("FEC refused: the 12 mode's bitrate and payload still written",
              until(lambda: statement(1, 12000) or venc["video0.bitrate"] == 12000) and
              venc["outgoing.max_payload_size"] == 2200)
        end = time.time() + 3.0  # up past the 1 s hold-off: FEC off wanted, refused at each 1 s retry
        while time.time() < end:
            statement(1, 12000)
            time.sleep(0.1)
        check("a repeated refusal is logged once", venc["outgoing.fec"] is True and log_lines("refused") == 1)
        check("FEC still refused: a mode change reaches venc beside it",
              until(lambda: statement(1, 8000) or venc["video0.bitrate"] == 8000) and
              venc["outgoing.max_payload_size"] == 1400 and venc["outgoing.fec"] is True)
        refuse_fec = False
        # now_link stops: with no statement for 1 s venc is left alone, so a
        # value set by hand stays; the next statement puts it right at once.
        answering = False
        time.sleep(1.5)
        venc["video0.bitrate"] = 5000
        answering = True
        n = len(sets)
        time.sleep(2.0)
        check("no statement: venc left alone", venc["video0.bitrate"] == 5000 and len(sets) == n and
              log_lines("no statement") == 1)
        check("statements again: put right at once",
              until(lambda: statement(1, 8000) or venc["video0.bitrate"] == 8000, 1.0))
        # D44, the range mode: its bitrate and payload and FEC on, live, then
        # the sensor mode that holds 50 fps, pinned last (a venc restart that
        # saves the live fields with it), venc's own sensor.mode kept first;
        # FEC stays on past the hold-off.
        check("no sensor mode written outside the range mode", not any(x.startswith("SET") for x in sets))
        n = len(sets)
        check("range: 4000, 833 bytes (venc's parity, 25 % unreported), FEC on, then sensor mode 6 (pad 0's), last",
              until(lambda: statement(1, 4000) or venc["sensor.mode"] == 6) and sets[-1] == "SET sensor.mode=6" and
              "outgoing.max_payload_size=833&video0.bitrate=4000" in sets[n:] and venc["outgoing.fec"] is True)
        with open(kept) as f:
            check("venc's own sensor.mode kept: -1", f.read() == "-1\n")
        end = time.time() + 2.5
        while time.time() < end:
            statement(1, 4000)
            time.sleep(0.1)
        check("range: FEC still on past the hold-off, mode pinned once",
              venc["outgoing.fec"] is True and sum(x.startswith("SET") for x in sets) == 1)
        # Leaving it while venc restarts: its own -1 back once it answers.
        answering = False
        for _ in range(5):
            statement(1, 8000)
            time.sleep(0.1)
        answering = True
        check("leaving range while venc is away: -1 back once it answers, with the 8 mode's fields",
              until(lambda: statement(1, 8000) or venc["sensor.mode"] == -1) and sets[-1] == "SET sensor.mode=-1" and
              venc["video0.bitrate"] == 8000 and venc["outgoing.max_payload_size"] == 1400)
        check("and the kept mode's file gone once venc has it", until(lambda: statement(1, 8000) or not os.path.exists(kept)))
        # Leaving it straight after the pin, while venc still reports the old
        # running mode (review of #82): put back all the same.
        pinned = until(lambda: statement(1, 4000) or venc["sensor.mode"] == 6)
        inside = time.time() < stale[1]  # venc still reports mode 5 running
        check("range, then 8 inside the pin's restart: -1 back",
              pinned and inside and until(lambda: statement(1, 8000) or venc["sensor.mode"] == -1))
        # A camera switched into the range mode while the link is down (the
        # statement states the cap, D44): set at once, without waiting for up.
        check("range while down: set at once",
              until(lambda: statement(0, 4000) or venc["sensor.mode"] == 6) and venc["video0.bitrate"] == 4000)
        # wbn_venc restarted in the range mode, the mode left after: put back from the file.
        p.terminate()
        p.wait(timeout=5)
        p = start()
        check("a new wbn_venc leaving range: -1 back from the file",
              until(lambda: statement(1, 8000) or venc["sensor.mode"] == -1) and
              until(lambda: statement(1, 8000) or not os.path.exists(kept)))
        # A sensor mode set by hand outside the range mode, and a new wbn_venc: left as it is.
        p.terminate()
        p.wait(timeout=5)
        venc["sensor.mode"] = 1
        n = len(sets)
        p = start()
        end = time.time() + 1.5
        while time.time() < end:
            statement(1, 8000)
            time.sleep(0.1)
        check("a hand-set mode at start: left as it is", venc["sensor.mode"] == 1 and
              not any(x.startswith("SET") for x in sets[n:]))
        # From it, range and back: mode 1 again, not the fps's.
        check("hand-set 1, range, back: 1 again",
              until(lambda: statement(1, 4000) or venc["sensor.mode"] == 6) and
              until(lambda: statement(1, 8000) or venc["sensor.mode"] == 1))
        # D46, auto's datagram follows venc's FEC parity percent: 50 % gives
        # 1389 bytes on the 8000 rung; a venc without outgoing.fec_percent
        # (before 0.96.24) counts as 25 %, the rung's 1667.
        venc["outgoing.fec_percent"] = 50
        check("auto: the datagram follows venc's 50 % parity",
              until(lambda: statement_auto(1, 8000) or venc["outgoing.max_payload_size"] == 1389, 5.0) and
              venc["outgoing.fec"] is True)
        # A percent read with no answer is not a venc without the field: the
        # 50 % size stays, and the read is tried again a second after it was
        # given up (0.5 s over the socket; here HTTP hangs up at once).
        silent.add("outgoing.fec_percent")
        n, r0 = len(sets), len(reads.get("outgoing.fec_percent", []))
        t = reads.setdefault("outgoing.fec_percent", [])
        check("auto: an unanswered percent read keeps the size and retries a second later",
              until(lambda: statement_auto(1, 8000) or len(t) >= r0 + 2, 13.0) and
              t[r0 + 1] - t[r0] < 2.0 and venc["outgoing.max_payload_size"] == 1389 and len(sets) == n)
        silent.clear()
        del venc["outgoing.fec_percent"]
        check("auto: a venc without fecPercent gets the 25 % size",
              until(lambda: statement_auto(1, 8000) or venc["outgoing.max_payload_size"] == 1667, 12.0))
        check("out of auto: the 8 mode's fixed size",
              until(lambda: statement(1, 8000) or venc["outgoing.max_payload_size"] == 1400, 12.0))
        # D44 on Star6E (2026-12-13): the IMX335's modes are ranges, and
        # venc's own pick (mode 3, 3..100) holds 50, so no pin (no restart):
        # video0.fps goes to 50 live, venc's own 100 kept, and back on
        # leaving, from a new wbn_venc too. The CV610's fixed modes above
        # never had their rate written.
        check("fixed-rate modes (CV610): video0.fps never written", not any("video0.fps" in x for x in sets))
        cv610 = list(MODES)
        MODES[:] = [(0, 2560, 1920, 3, 30), (1, 2560, 1920, 3, 60), (2, 2560, 1440, 3, 90), (3, 2176, 1224, 3, 100),
                    (4, 1920, 1080, 3, 120)]
        pick[0], venc["video0.fps"], venc["sensor.mode"] = 3, 100, -1  # venc picks (the hand-set 1 above undone)
        stale[1] = 0.0  # no restart under way: the IMX662's mode 6 is not in this table
        kept_fps = os.path.join(state.name, "venc_fps")
        n = len(sets)
        check("Star6E range: venc's own mode 3 left, 50 fps live",
              until(lambda: statement(1, 4000) or venc["video0.fps"] == 50) and "video0.fps=50" in sets[n:] and
              venc["sensor.mode"] == -1 and not any(x.startswith("SET") for x in sets[n:]))
        with open(kept_fps) as f:
            check("venc's own video0.fps kept: 100", f.read() == "100\n")
        check("Star6E out of range: 100 back, the file gone",
              until(lambda: statement(1, 8000) or venc["video0.fps"] == 100) and
              until(lambda: statement(1, 8000) or not os.path.exists(kept_fps)))
        check("Star6E auto: 50 fps too", until(lambda: statement_auto(1, 8000) or venc["video0.fps"] == 50))
        p.terminate()
        p.wait(timeout=5)
        p = start()
        check("a new wbn_venc leaving auto: 100 back from the file",
              until(lambda: statement(1, 8000) or venc["video0.fps"] == 100) and
              until(lambda: statement(1, 8000) or not os.path.exists(kept_fps)))
        # A persisting set from elsewhere (venc's WebUI) in the range mode
        # saves the live 50, and venc's next start picks mode 1 (3..60) from
        # it (.119, 2026-12-14): venc's own 100 saved back and a restart, so
        # venc picks mode 3 again; never a pin of mode 1.
        check("Star6E range again: 50 fps live", until(lambda: statement(1, 4000) or venc["video0.fps"] == 50))
        n = len(sets)
        pick[0] = 1  # venc restarted from the saved 50
        # Review: a sync forced (auto's statement) right after the restart,
        # while venc still reports mode 1 with its rate back, is waited out:
        # no pin.
        until(lambda: statement(1, 4000) or "RESTART" in sets[n:], 13.0)
        check("a saved 50: venc's own rate saved back, restarted, then 50 on mode 3",
              until(lambda: statement_auto(1, 8000) or (pick[0] == 3 and venc["video0.fps"] == 50), 25.0) and
              sets[n:].index("SET video0.fps=100") + 1 == sets[n:].index("RESTART") and
              venc["sensor.mode"] == -1 and not any(x.startswith("SET sensor.mode") for x in sets[n:]))
        n = len(sets)
        for i in range(10):  # a sync forced at each statement: range, auto, range...
            (statement_auto if i % 2 else statement)(1, 8000 if i % 2 else 4000)
            time.sleep(0.3)
        check("held on mode 3 through forced syncs: no second restart, no pin",
              "RESTART" not in sets[n:] and not any(x.startswith("SET sensor.mode") for x in sets[n:]) and
              any(x.startswith("outgoing.max_payload_size") for x in sets[n:]))
        check("leaving: 100 back, the file gone",
              until(lambda: statement(1, 8000) or venc["video0.fps"] == 100) and
              until(lambda: statement(1, 8000) or not os.path.exists(kept_fps)))
        # Review: the restart's answer dropped, and venc reporting mode 1
        # after it with the rate already back: the restart asked again,
        # never a pin of mode 1.
        check("Star6E range again: 50 fps live", until(lambda: statement(1, 4000) or venc["video0.fps"] == 50))
        n = len(sets)
        pick[0], drop_restart[0] = 1, 1
        check("a saved 50, the restart's answer dropped: restarted again, no pin, 50 on mode 3",
              until(lambda: statement(1, 4000) or (pick[0] == 3 and venc["video0.fps"] == 50 and
                                                   sets[-1] == "video0.fps=50"), 25.0) and
              sets[n:].count("SET video0.fps=100") == 1 and sets[n:].count("RESTART") == 2 and
              not any(x.startswith("SET sensor.mode") for x in sets[n:]))
        # Review: the range mode left right after a saved 50: venc's own
        # rate saved back and a restart there too, not 100 live on mode 1.
        n = len(sets)
        pick[0] = 1
        check("leaving right after a saved 50: saved back, restarted, mode 3, the file gone",
              until(lambda: statement(1, 8000) or (pick[0] == 3 and venc["video0.fps"] == 100 and
                                                   not os.path.exists(kept_fps)), 25.0) and
              "SET video0.fps=100" in sets[n:] and sets[n:][sets[n:].index("SET video0.fps=100") + 1] == "RESTART" and
              not any(x.startswith("SET sensor.mode") for x in sets[n:]))
        venc["video0.fps"] = 60  # a mode-1 range whose top 50 does not divide: left as it is
        venc["sensor.mode"] = 1
        n = len(sets)
        end = time.time() + 1.5
        while time.time() < end:
            statement(1, 4000)
            time.sleep(0.1)
        check("Star6E range on 3..60: the rate left as it is", venc["video0.fps"] == 60 and
              not any("video0.fps" in x for x in sets[n:]))
        # Review of this change: two modes of one size, venc's own (3..30)
        # not holding 50: the pin, then 50 live. Leaving puts the rate back
        # before the mode, since venc's persisting /api/v1/set saves its
        # running config, a live 50 included.
        statement(1, 8000)
        until(lambda: statement(1, 8000) or venc["sensor.mode"] == 1)
        MODES[:] = [(0, 1920, 1080, 3, 30), (1, 1920, 1080, 3, 100)]
        pick[0], venc["video0.fps"], venc["sensor.mode"] = 0, 30, -1
        p.terminate()
        p.wait(timeout=5)
        for f in (kept, kept_fps):
            if os.path.exists(f):
                os.unlink(f)
        p = start()
        n = len(sets)
        check("two modes of one size: pinned to 3..100, then 50 live",
              until(lambda: statement(1, 4000) or venc["video0.fps"] == 50, 13.0) and "SET sensor.mode=1" in sets[n:])
        n = len(sets)
        back = until(lambda: statement(1, 8000) or (venc["sensor.mode"] == -1 and venc["video0.fps"] == 30), 13.0)
        check("leaving: the rate back before the mode", back and "video0.fps=30" in sets[n:] and
              sets[n:].index("video0.fps=30") < sets[n:].index("SET sensor.mode=-1"))
        MODES[:], pick[0], venc["video0.fps"], venc["sensor.mode"] = cv610, None, 94, -1
        # AUTO 60 (mode 4, D46 2026-12-15), switched to and from AUTO 50 with
        # no restart of wbn_venc. CV610: the hold is a pin of the sensor mode
        # that holds the rate, mode 1 for 60 and mode 6 for 50; venc's own -1
        # stays kept until auto ends. FEC is auto's at 33 % parity (venc's own
        # 25 kept in venc_fec_pct and put back when AUTO 60 ends), and the
        # datagram the size for 6 a 60 fps frame at that parity (2611 bytes
        # on the 8000 rung, not 1667), set in one write after the percent.
        kept_pct = os.path.join(state.name, "venc_fec_pct")
        venc["outgoing.fec_percent"] = 25
        check("AUTO 50: pinned to 6, venc's parity untouched",
              until(lambda: statement_auto(1, 8000) or venc["sensor.mode"] == 6) and
              venc["outgoing.fec_percent"] == 25 and not os.path.exists(kept_pct))
        n = len(sets)
        check("AUTO 60: pinned to 1, venc's own still kept, 33 % parity, the datagram for 6 a frame, auto's FEC",
              until(lambda: statement_auto60(1, 8000) or (venc["sensor.mode"] == 1 and
                                                           venc["outgoing.max_payload_size"] == 2611 and
                                                           venc["outgoing.fec_percent"] == 33)) and
              os.path.exists(kept) and venc["outgoing.fec"] is True and venc["video0.bitrate"] == 8000 and
              venc["outgoing.fec_percent"] == 33 and open(kept_pct).read().strip() == "25" and
              "SET sensor.mode=1" in sets[n:] and "SET sensor.mode=-1" not in sets[n:] and
              sets[n:][sets[n:].index("SET sensor.mode=1") - 1] == "outgoing.fec_percent=25" and
              "outgoing.fec_percent=33" in sets[n:][sets[n:].index("SET sensor.mode=1"):])
        # The pin is a persisting set: venc's own 25 % went back live before it, so
        # the saved config never holds AUTO 60's 33 (it is set again after).
        check("the pin to 1 saved venc's own 25 %, not 33", saved.get("outgoing.fec_percent") == 25)
        check("AUTO 60, then the range mode: pinned to 6, venc's 25 % back, the file gone",
              until(lambda: statement(1, 4000) or (venc["sensor.mode"] == 6 and venc["outgoing.fec_percent"] == 25 and
                                                   not os.path.exists(kept_pct))) and
              os.path.exists(kept) and venc["outgoing.max_payload_size"] == 833)
        check("and back in AUTO 60: 1, 33 %", until(lambda: statement_auto60(1, 8000) or (
            venc["sensor.mode"] == 1 and venc["outgoing.fec_percent"] == 33 and os.path.exists(kept_pct))))
        check("AUTO 60 left for the 8 mode: venc's own -1 and 25 % back, the files gone",
              until(lambda: statement(1, 8000) or (venc["sensor.mode"] == -1 and not os.path.exists(kept) and
                                                   venc["outgoing.fec_percent"] == 25 and
                                                   not os.path.exists(kept_pct))) and
              saved.get("outgoing.fec_percent") == 25 and saved.get("sensor.mode") == -1)
        # Star6E (ranged modes, where the hold is a live video0.fps). AUTO 50
        # holds 50 live on venc's own mode 3 (top 100). 60 does not divide
        # 100, so AUTO 60 pins mode 1 (2560x1920, top 60: operator,
        # 2026-12-15), venc's own 100 put back before the pin (which saves
        # venc's running config) and 60 set live after it. The 50 hold has no
        # mode of that capture size: venc's own mode goes back, and 50 is held
        # on it. A switch at a cap both autos have (6000) is a change too.
        MODES[:] = [(0, 2560, 1920, 3, 30), (1, 2560, 1920, 3, 60), (2, 2560, 1440, 3, 90), (3, 2176, 1224, 3, 100),
                    (4, 1920, 1080, 3, 120)]
        pick[0], venc["video0.fps"], venc["sensor.mode"] = 3, 100, -1
        stale[1] = 0.0
        check("Star6E AUTO 50: 50 live, venc's own 100 kept",
              until(lambda: statement_auto(1, 6000) or (venc["video0.fps"] == 50 and
                                                        venc["outgoing.max_payload_size"] == 1250)) and
              os.path.exists(kept_fps) and venc["sensor.mode"] == -1)
        n = len(sets)
        check("Star6E AUTO 60 at the same cap: pinned to 1, 60 live, 33 %, the datagram for 6 a frame",
              until(lambda: statement_auto60(1, 6000) or (venc["sensor.mode"] == 1 and venc["video0.fps"] == 60 and
                                                           venc["outgoing.max_payload_size"] == 1958), 8.0) and
              venc["outgoing.fec_percent"] == 33 and open(kept).read().strip() == "-1" and
              open(kept_fps).read().strip() == "100")
        check("the pin to 1 saved venc's own 100 fps and 25 %, not a live hold",
              saved.get("video0.fps") == 100 and saved.get("outgoing.fec_percent") == 25 and
              sets[n:].index("video0.fps=100") < sets[n:].index("SET sensor.mode=1") < sets[n:].index("video0.fps=60"))
        n = len(sets)
        end = time.time() + 1.5
        while time.time() < end:
            statement_auto60(1, 12000 if time.time() + 0.7 < end else 8000)  # a rung step forces a sync
            time.sleep(0.1)
        check("Star6E AUTO 60: rung steps write no rate, no mode and no parity",
              venc["video0.fps"] == 60 and venc["sensor.mode"] == 1 and
              not any("video0.fps" in x or "sensor.mode" in x or "fec_percent" in x for x in sets[n:]) and
              any("video0.bitrate" in x for x in sets[n:]))
        n = len(sets)
        check("Star6E AUTO 60, then the range mode: venc's own mode back, 50 live on it",
              until(lambda: statement(1, 4000) or (venc["sensor.mode"] == -1 and venc["video0.fps"] == 50 and
                                                   not os.path.exists(kept)), 8.0) and
              os.path.exists(kept_fps) and saved.get("video0.fps") == 100 and
              sets[n:].index("video0.fps=100") < sets[n:].index("SET sensor.mode=-1") < sets[n:].index("video0.fps=50"))
        check("and back in AUTO 60: 1, 60", until(lambda: statement_auto60(1, 8000) or (
            venc["sensor.mode"] == 1 and venc["video0.fps"] == 60 and venc["outgoing.max_payload_size"] == 2611), 8.0))
        check("Star6E AUTO 60 left for the 8 mode: venc's own mode, 100 and 25 %, the files gone",
              until(lambda: statement(1, 8000) or (venc["outgoing.max_payload_size"] == 1400 and
                                                   venc["sensor.mode"] == -1 and not os.path.exists(kept) and
                                                   not os.path.exists(kept_fps) and
                                                   not os.path.exists(kept_pct)), 8.0) and
              venc["video0.fps"] == 100 and venc["outgoing.fec_percent"] == 25 and saved.get("video0.fps") == 100)
        # Review: venc's own mode 4 (top 120) holds 60 live with no pin, and has
        # no 50; AUTO 50 then leaves venc's own rate, not AUTO 60's live 60.
        pick[0], venc["video0.fps"] = 4, 120
        n = len(sets)
        check("Star6E on 3..120, AUTO 60: 60 live, no pin, venc's own 120 kept",
              until(lambda: statement_auto60(1, 8000) or venc["video0.fps"] == 60, 8.0) and
              venc["sensor.mode"] == -1 and open(kept_fps).read().strip() == "120")
        check("then AUTO 50, which mode 4 does not hold: venc's own 120 back, the file gone, no pin",
              until(lambda: statement_auto(1, 8000) or (venc["video0.fps"] == 120 and not os.path.exists(kept_fps)), 8.0) and
              not any("sensor.mode" in x for x in sets[n:]))
        until(lambda: statement(1, 8000) or venc["outgoing.max_payload_size"] == 1400)
        pick[0], venc["video0.fps"] = 3, 100
        # A venc without outgoing.fecPercent: AUTO 60 leaves the parity alone (and keeps no file); counted
        # as 25 %, its datagram on the 8000 rung is 2778.
        del venc["outgoing.fec_percent"]
        check("AUTO 60 on a venc without fecPercent: no parity write, no file",
              until(lambda: statement_auto60(1, 8000) or venc["video0.fps"] == 60, 8.0) and
              until(lambda: statement_auto60(1, 8000) or venc["outgoing.max_payload_size"] == 2778) and
              not os.path.exists(kept_pct))
        until(lambda: statement(1, 8000) or (venc["outgoing.max_payload_size"] == 1400 and venc["sensor.mode"] == -1), 8.0)
        MODES[:], pick[0], venc["video0.fps"], venc["sensor.mode"] = cv610, None, 94, -1
        # The watchdog. venc dead (no answer, and no process named as venc's):
        # with its pidfile there, started with its init script after 5 s, its
        # log's tail kept first, and with no signal blocked (venc's restart
        # and stop are signals).
        def starts():
            try:
                with open(started) as f:
                    return f.read().count("start\n")
            except FileNotFoundError:
                return 0

        def restart():
            nonlocal p
            p.terminate()
            p.wait(timeout=5)
            p = start()
        restart()
        open(pidfile, "w").close()
        with open(os.path.join(root.name, "var/run/waybeam.log"), "w") as f:
            f.write("last words\n")
        answering = False
        t0 = time.time()
        check("dead with its pidfile: started once, after 5 s",
              until(lambda: statement(1, 8000) or starts() == 1, 8.0) and time.time() - t0 >= 4.5 and
              not until(lambda: statement(1, 8000) or starts() > 1, 1.5))
        with open(started) as f:
            blk = [line.split(":")[1] for line in f if line.startswith("SigBlk")]
        check("the start has no signal blocked (wbn_venc's are)", blk and int(blk[0], 16) == 0)
        with open(os.path.join(root.name, "var/run/waybeam.log.died")) as f:
            check("venc's log kept first", f.read() == "last words\n")
        check("the start's end logged", until(lambda: statement(1, 8000) or log_lines("start ended: exit 0") == 1))
        # A venc process there (a restart's other side, or a hand-run venc): never.
        restart()
        fake = os.path.join(root.name, "waybeam")
        with open("/bin/sleep", "rb") as a, open(fake, "wb") as b:
            b.write(a.read())
        os.chmod(fake, 0o755)
        held = subprocess.Popen([fake, "12"])
        n = starts()
        check("a venc process there: not started", not until(lambda: statement(1, 8000) or starts() > n, 9.0))
        held.terminate()
        held.wait()
        # No pidfile (a stop, or a Star6E/Maruko start), but wbn_venc asked
        # venc to restart (the range mode's pin) and it never came back: started.
        os.unlink(pidfile)
        answering = True
        restart()
        venc["sensor.mode"] = -1
        check("range pin asked for", until(lambda: statement(1, 4000) or venc["sensor.mode"] == 6))
        answering = False
        n = starts()
        # (the next read-back is 10 s after the pin, then 5 s without venc)
        check("dead after its pin, no pidfile: started",
              until(lambda: statement(1, 4000) or starts() > n, 18.0))
        answering = True
        if ctl:
            check("all of it over the socket, none over HTTP", http_gets[0] == 0)
            # A dead venc's socket file: nobody serves it, so HTTP.
            os.unlink(ctl_path)
            with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as dead:
                dead.bind(ctl_path)
            check("a socket nobody serves: HTTP", until(lambda: statement(1, 12000) or venc["video0.bitrate"] == 12000))
            os.unlink(ctl_path)
            serve_ctl(ctl_path)
            n = http_gets[0]
            check("served again: the socket", until(lambda: statement(1, 8000) or venc["video0.bitrate"] == 8000))
            check("and nothing more over HTTP", http_gets[0] == n)
        check("the route is logged when it changes", log_lines("venc over") == starts_of[0] + (2 if ctl else 0))
    finally:
        p.terminate()
        check("stops on SIGTERM", p.wait(timeout=5) == 0)
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
