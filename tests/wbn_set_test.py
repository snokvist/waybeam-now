#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""wbn_set with the real settings CGI, against stand-ins for now_link and venc
(no radio, no camera). Usage: wbn_set_test.py <path to wbn_set>"""
import http.server
import os
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse

PKG = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "packaging")
link = {"power": -48, "trial": None, "jp": "idle", "up": True, "race": False, "step": 1, "asked": 0, "hold": 2.5, "max": None}  # now_link: its power, and (way back, deadline)
venc = {"rec": False, "fec": True, "delay": 0, "busy": 0}
asked = []
fail = 0


def check(what, ok):
    global fail
    print(("ok   " if ok else "FAIL ") + what, flush=True)
    fail |= not ok


snap = {"t": 0.0, "s": ""}  # /live from before the last POST, for as long as now_link may still show it


class Now(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def answer(self, body, code=200):
        self.send_response(code)
        self.end_headers()
        self.wfile.write(body.encode())

    def do_GET(self):
        if link["trial"] and time.time() >= link["trial"][1]:
            link["power"], link["trial"] = link["trial"][0], None
        self.answer(snap["s"] if time.time() - snap["t"] < 0.07 else self.live())

    def live(self):
        return ('{"t":1,"up":true,"jp":"%s","txq":%d%s}' % (link["jp"], link["power"], (',"txt":%d' % link["asked"] if link["trial"] else "") + (',"txm":%d' % link["max"] if link["max"] is not None else "")))

    def do_POST(self):
        asked.append(self.path)
        snap["s"], snap["t"] = self.live(), time.time()
        q = dict(urllib.parse.parse_qsl(self.path.partition("?")[2]))
        if not link["up"]:
            return self.answer("no\n", 503)
        if "keep" in q:
            if link["race"]:
                link["power"], link["trial"], link["race"] = link["trial"][0], None, False
            if not link["trial"] or link["asked"] != int(q["qdb"]):
                return self.answer("not on trial\n", 409)
            link["trial"] = None
            return self.answer("%d\n" % link["power"])
        if q["qdb"] == "auto":
            link["trial"] = None
            return self.answer("auto\n")
        was, link["asked"] = link["power"], int(q["qdb"])
        link["power"] = link["asked"] // link["step"] * link["step"]
        link["trial"] = (link["trial"][0] if link["trial"] else was, time.time() + link["hold"]) if "trial_s" in q else None
        self.answer("%d\n" % link["power"])


class Venc(Now):
    def handle_one_request(self):
        try:
            super().handle_one_request()
        except BrokenPipeError:
            pass  # wbn_set waits 0.5 s

    def do_GET(self):
        time.sleep(venc["delay"])
        if "set?" in self.path and venc["busy"]:
            venc["busy"] -= 1
            return self.answer('{"ok":false,"error":{"code":"paused"}}', 503)
        if "/record/start" in self.path or "/record/stop" in self.path:
            venc["rec"] = "start" in self.path
        if "outgoing.fec=" in self.path:
            venc["fec"] = self.path.endswith("true")
        self.answer('{"ok":true,"data":{"active":%s,"field":"outgoing.fec","value":%s}}' % (str(venc["rec"]).lower(), str(venc["fec"]).lower()))


def serve(h):
    s = http.server.ThreadingHTTPServer(("127.0.0.1", 0), h)
    threading.Thread(target=s.serve_forever, daemon=True).start()
    return s.server_address[1]


root = tempfile.mkdtemp()
etc = root + "/etc/waybeam-now"
for d in (etc, root + "/proc", root + "/dev", root + "/tmp"):
    os.makedirs(d)
shutil.copy(PKG + "/www/cgi-bin/settings", root + "/cgi")
for c in ("now_link.conf", "wbn_venc.conf"):
    shutil.copy(PKG + "/" + c, etc)
open(root + "/proc/mounts", "w").close()
np, vp = serve(Now), serve(Venc)
wget = root + "/wget"  # the CGI's requests, to the stand-ins
with open(wget, "w") as f:
    f.write("#!/bin/sh\nfor a; do case $a in http://127.0.0.1:8093*) a=http://127.0.0.1:%d${a#http://127.0.0.1:8093} ;; "
            "http://127.0.0.1/*) a=http://127.0.0.1:%d${a#http://127.0.0.1} ;; esac; set -- \"$@\" \"$a\"; shift; done\nexec wget \"$@\"\n" % (np, vp))
os.chmod(wget, 0o755)
tag = "@wbn-set-test-%d" % os.getpid()
out = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
out.bind("\0" + tag[1:] + "-out")


def start():
    return subprocess.Popen([sys.argv[1], "--in", tag + "-in", "--out", tag + "-out", "--live", "127.0.0.1:%d" % np, "--venc", "127.0.0.1:%d" % vp,
                             "--cgi", root + "/cgi", "--etc", etc], env=dict(os.environ, ROOT=root, WGET=wget))


last = {}


def wait(s=6, **want):
    """The first report that says all of `want` (None: a name it must not have)."""
    end = time.time() + s
    while time.time() < end:
        out.settimeout(max(0.01, end - time.time()))
        try:
            text = out.recv(512).decode()
        except socket.timeout:
            break
        last.clear()
        last.update(p.split("=") for p in text.split(" "))
        if want.get("st") == "ok" and last.get("n") == str(want.get("n")) and last.get("st") == "ok":
            s = end = 0  # the first ok must already have the values
        if all(last.get(k) == (None if v is None else str(v)) for k, v in want.items()):
            return True
    print("     last:", last)
    return False


n = 0


def ask(text):
    global n
    n += 1
    s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    s.sendto(bytes([n]) + text.encode(), "\0" + tag[1:] + "-in")
    s.close()
    return n


def conf(name, key):
    return [x.split("=")[1].strip().strip('"') for x in open(etc + "/" + name) if x.startswith(key + "=")][-1]


p = start()
try:
    check("says what is set, unasked", wait(txpwr_qdb=-48, txpwr_saved=-48, fec="auto", rec=0, card=0, rec_boot=0, n=None, trial=None))
    k = ask("txpwr_qdb=-60")
    check("a lower power: on trial, not saved, and at once shown so", wait(n=k, st="trying") and last["trial"] == last["txpwr_qdb"] == "-60" and last["txpwr_saved"] == "-48" and conf("now_link.conf", "TXPWR_QDB") == "-48")
    check("now_link holds the way back", asked[-1] == "/txpwr?qdb=-60&trial_s=20")
    b = ask("fec=off")
    check("another setting during it: refused", wait(n=b, st="refused", why="trial", trial=-60))
    b = ask("txpwr_keep=-50")
    check("keeping another power than the one on trial: refused", wait(n=b, st="refused", why="no_trial"))
    check("not kept: gone back, and said for that request", wait(n=k, st="back", trial=None, txpwr_qdb=-48))
    b = ask("txpwr_keep=-60")
    check("too late to keep it", wait(n=b, st="refused", why="no_trial") and link["power"] == -48)

    ask("txpwr_qdb=-20")
    check("a higher power on trial", wait(st="trying", trial=-20))
    k = ask("txpwr_keep=-20")
    check("kept: saved", wait(n=k, st="ok", trial=None, txpwr_qdb=-20, txpwr_saved=-20) and conf("now_link.conf", "TXPWR_QDB") == "-20")

    ask("txpwr_qdb=-50")
    wait(st="trying", trial=-50)
    link["race"] = True
    k = ask("txpwr_keep=-50")
    check("a keep just after it went back: refused, not applied, not saved",
          wait(n=k, st="refused", trial=None, txpwr_qdb=-20) and link["power"] == -20 and conf("now_link.conf", "TXPWR_QDB") == "-20")
    ask("txpwr_qdb=-50")
    wait(st="trying", trial=-50)
    os.chmod(etc, 0o555)
    k = ask("txpwr_keep=-50")
    if os.geteuid():  # root writes anyway
        check("a keep that cannot be saved: refused, and the saved power", wait(n=k, st="refused", trial=None, txpwr_qdb=-20) and link["power"] == -20)
        check("...and that answer stands", not wait(2.5, st="ok") and last["n"] == str(k))
    os.chmod(etc, 0o755)

    ask("txpwr_qdb=-70")
    check("on trial, and the helper dies", wait(st="trying"))
    p.send_signal(signal.SIGKILL)
    p.wait()
    time.sleep(2.6)
    p = start()
    check("the power went back without it", wait(txpwr_qdb=-20, txpwr_saved=-20, trial=None) and conf("now_link.conf", "TXPWR_QDB") == "-20")

    # A chip of 2 qdB steps, a helper started again during the trial, and the page saving the power on trial.
    link["step"], link["hold"] = 2, 20
    ask("txpwr_qdb=-45")
    check("a chip that rounds: the trial as asked, the power as applied", wait(st="trying", trial=-45, txpwr_qdb=-46))
    p.kill()
    p.wait()
    p = start()
    check("a new helper finds the trial", wait(trial=-45, txpwr_qdb=-46))
    k = ask("txpwr_keep=-45")
    check("...and can keep it", wait(n=k, st="ok", trial=None, txpwr_saved=-45, txpwr_qdb=-46))
    k = ask("txpwr_qdb=-51")
    wait(st="trying", trial=-51)
    text = open(etc + "/now_link.conf").read().replace('TXPWR_QDB="-45"', 'TXPWR_QDB="-51"')
    open(etc + "/now_link.conf", "w").write(text)
    link["trial"] = None
    check("the page saves it during the trial: ok", wait(n=k, st="ok", trial=None, txpwr_saved=-51))
    link["step"], link["hold"], link["power"] = 1, 2.5, -20
    open(etc + "/now_link.conf", "w").write(text.replace("-51", "-20"))
    check("a conf changed elsewhere is seen", wait(8, txpwr_saved=-20, txpwr_qdb=-20))

    link["max"] = -20
    ask("txpwr_qdb=-60")
    wait(st="trying")
    k = ask("txpwr_qdb=auto")  # during a trial too: the way out of one too low
    check("auto: saved, no trial", wait(n=k, st="ok", txpwr_saved=None, txpwr_auto=1, txpwr_max=-20, trial=None) and conf("now_link.conf", "TXPWR_QDB") == "auto")
    check("...and the trial it ended says nothing after it", not wait(3, st="back"))
    ask("txpwr_qdb=-20")
    wait(st="trying")
    ask("txpwr_keep=-20")
    check("a power kept ends auto", wait(st="ok", txpwr_saved=-20, txpwr_auto=0))
    k = ask("txpwr_qdb=-16")
    check("over the camera's limit: refused, and why", wait(n=k, st="refused", why="limit") and link["power"] == -20)

    link["up"] = False
    k = ask("txpwr_qdb=-30")
    check("now_link refusing: refused, nothing saved", wait(n=k, st="refused", why="failed") and conf("now_link.conf", "TXPWR_QDB") == "-20")
    link["up"], link["jp"] = True, "trial"
    k = ask("txpwr_qdb=-30")
    check("during a jump: refused", wait(n=k, st="refused", why="moving"))
    link["jp"] = "idle"

    k = ask("rec=1")
    check("record with no card: refused, and why", wait(n=k, st="refused", why="no_card", rec=0))
    os.makedirs(root + "/mnt/sda1")
    with open(root + "/proc/mounts", "w") as f:
        f.write("/dev/sda1 /mnt/sda1 vfat rw 0 0\n")
    k = ask("rec=1")
    check("record", wait(n=k, st="ok", rec=1, card=1))
    k = ask("rec=0")
    check("and stop", wait(n=k, st="ok", rec=0))
    k = ask("rec_boot=1")
    check("record from power-on", wait(n=k, st="ok", rec_boot=1) and conf("wbn_venc.conf", "RECORD_BOOT") == "yes")
    k = ask("fec=off")
    check("FEC off: venc's own, off", wait(n=k, st="ok", fec="off") and conf("wbn_venc.conf", "FEC") == "keep" and not venc["fec"])
    ask("fec=auto")
    wait(st="ok", fec="auto")
    venc["busy"] = 2
    k = ask("fec=off")
    check("FEC off while venc restarts: tried again", wait(8, n=k, st="ok", fec="off"))
    ask("fec=auto")
    wait(st="ok", fec="auto")
    venc["busy"] = 99
    k = ask("fec=off")
    check("venc refusing it: automatic FEC stays", wait(9, n=k, st="refused", fec="auto") and conf("wbn_venc.conf", "FEC") == "auto")
    venc["busy"] = 0
    k = ask("fec=on")
    check("FEC on", wait(n=k, st="ok", fec="on") and venc["fec"])
    k = ask("fec=auto")
    check("FEC auto", wait(n=k, st="ok", fec="auto") and conf("wbn_venc.conf", "FEC") == "auto")

    # The CGI's GET failing once after a request: what is not known is left out, then asked again.
    os.rename(root + "/cgi", root + "/cgi.real")
    with open(root + "/cgi", "w") as f:
        f.write('[ "$REQUEST_METHOD" = POST ] && exec sh %s/cgi.real; mv %s/cgi.real %s/cgi; echo broken\n' % (root, root, root))
    k = ask("rec_boot=0")
    check("no state after a request: its value is left out", wait(n=k, st="ok", rec_boot=None))
    check("...and asked again", wait(8, n=k, rec_boot=0))
    ask("rec_boot=1")
    wait(st="ok", rec_boot=1)

    # The CGI's GET hanging, then failing at the start: requests are still taken, and answered.
    os.rename(root + "/cgi", root + "/cgi.real")
    with open(root + "/cgi", "w") as f:
        f.write('[ "$REQUEST_METHOD" = GET ] && [ -e %s/hang ] && exec sleep 20\n[ "$REQUEST_METHOD" = GET ] && [ -e %s/bad ] && exit 1\nexec sh %s/cgi.real\n' % (root, root, root))
    open(root + "/hang", "w").close()
    k = ask("rec_boot=1")
    check("a GET that hangs: the request is answered all the same", wait(5, n=k, st="ok", rec_boot=None))
    k = ask("txpwr_qdb=-60")
    check("...and the next one taken", wait(4, n=k, st="trying", trial=-60))
    check("...and its end said", wait(13, n=k, st="back", trial=None, txpwr_qdb=-20))  # a GET, a pause and a GET later
    os.remove(root + "/hang")
    p.kill()
    p.wait()
    open(root + "/bad", "w").close()
    p = start()
    time.sleep(1)
    os.remove(root + "/bad")
    link["hold"] = 8
    k = ask("txpwr_qdb=-60")
    check("no state at the start, then a trial: said while it lasts", wait(3, n=k, st="trying", trial=-60, txpwr_saved=-20, rec_boot=1))
    k = ask("txpwr_keep=-60")
    check("...and kept", wait(n=k, st="ok", trial=None, txpwr_saved=-60))
    link["hold"] = 2.5

    before = open(etc + "/now_link.conf").read() + open(etc + "/wbn_venc.conf").read()
    for bad in ("rec=2", "txpwr_qdb=5", "key=00", "txpwr_qdb=-40&action=key", "x", "", "fec=auto;reboot"):
        k = ask(bad)
        if bad:  # one byte alone is no request
            check("refused: " + repr(bad), wait(n=k, st="refused", why="bad"))
    check("nothing written", before == open(etc + "/now_link.conf").read() + open(etc + "/wbn_venc.conf").read())

    venc["delay"] = 1.2
    a = ask("rec=1")
    wait(n=a, st="applying")
    b = ask("rec_boot=0")
    check("a second request meanwhile: refused", wait(n=b, st="refused", why="busy"))
    check("the first one still answered", wait(n=a, st="ok", rec_boot=1))
    venc["delay"] = 0
    p.send_signal(signal.SIGTERM)
    check("SIGTERM: ends with 0", p.wait(3) == 0)
finally:
    p.kill()
    shutil.rmtree(root)
sys.exit(fail)
