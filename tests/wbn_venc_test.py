#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""wbn_venc against a stand-in venc and hand-sent statements (no radio, no
camera): what it writes at start, on a mode change, as the link goes up and
down, and after venc was away. Usage: wbn_venc_test.py <path to wbn_venc>."""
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

FIELDS = {"video0.bitrate": 8000, "outgoing.fec": True, "outgoing.max_payload_size": 1400}
venc = dict(FIELDS)
sets = []       # every /live/set query, in order
answering = True


def js(v):
    return "true" if v is True else "false" if v is False else str(v)


class Venc(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        path, _, q = self.path.partition("?")
        code, body = 404, '{"ok":false,"error":{"code":"not_found","message":"unknown config field"}}'
        if not answering:
            code, body = 503, '{"ok":false,"error":{"code":"busy","message":"restarting"}}'
        elif path == "/api/v1/get" and q in venc:
            code, body = 200, '{"ok":true,"data":{"field":"%s","value":%s}}' % (q, js(venc[q]))
        elif path == "/api/v1/live/set":
            pairs = urllib.parse.parse_qsl(q)
            if pairs and all(k in venc for k, _ in pairs):
                sets.append(q)
                for k, v in pairs:
                    venc[k] = v == "true" if isinstance(venc[k], bool) else int(v)
                code, body = 200, '{"ok":true,"data":{"applied":%d}}' % len(pairs)
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.end_headers()
        self.wfile.write(body.encode())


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
    global answering
    srv = http.server.HTTPServer(("127.0.0.1", 0), Venc)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    state = tempfile.mkdtemp()
    with open(os.path.join(state, "cap"), "w") as f:
        f.write("12000\n")
    name = "@wbn-venc-test-%d" % os.getpid()
    p = subprocess.Popen([sys.argv[1], "--fec-auto", "--fec-hold-s", "1", "--statement", name, "--venc",
                          "127.0.0.1:%d" % srv.server_port, "--state", state],
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    tx = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)

    def statement(up, cap):
        try:
            tx.sendto(struct.pack("<2sBBIII", b"WN", 1, up, cap, 0, 0), b"\0" + name[1:].encode())
        except OSError:
            pass  # not bound yet

    try:
        # No statement: no now_link, and venc is left alone.
        time.sleep(0.5)
        check("no statement: nothing written", not sets)
        # The first statement, the link down (a camera boots blind): the stored
        # mode's bitrate and its payload ceiling; FEC is already on, so not written.
        check("the first statement: the stored cap and the 12 mode's payload, in one write",
              until(lambda: statement(0, 0) or
                    venc["video0.bitrate"] == 12000 and venc["outgoing.max_payload_size"] == 2200) and
              len(sets) == 1 and "outgoing.fec" not in sets[0])
        for _ in range(5):
            statement(0, 0)
            time.sleep(0.05)
        check("down: a cap of 0 changes nothing", len(sets) == 1 and venc["video0.bitrate"] == 12000)
        # Up in the 8 mode: the bitrate at once, the payload left, FEC off after the hold-off.
        t0 = time.time()
        check("a mode change: the bitrate, alone",
              until(lambda: statement(1, 8000) or venc["video0.bitrate"] == 8000) and sets[-1] == "video0.bitrate=8000" and
              venc["outgoing.max_payload_size"] == 2200 and venc["outgoing.fec"] is True)
        check("up for the hold-off: FEC off, not before",
              until(lambda: statement(1, 8000) or venc["outgoing.fec"] is False) and time.time() - t0 >= 0.9)
        n = len(sets)
        for _ in range(10):
            statement(1, 8000)
            time.sleep(0.05)
        check("nothing to change: nothing written", len(sets) == n)
        check("down: FEC on at once", until(lambda: statement(0, 0) or venc["outgoing.fec"] is True, 1.0))
        # venc away while a change is wanted: written once it answers again.
        answering = False
        for _ in range(3):
            statement(1, 12000)
            time.sleep(0.05)
        check("venc away: nothing written", venc["video0.bitrate"] == 8000)
        answering = True
        check("venc back: the change is written", until(lambda: venc["video0.bitrate"] == 12000, 3.0))
    finally:
        p.terminate()
        check("stops on SIGTERM", p.wait(timeout=5) == 0)
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
