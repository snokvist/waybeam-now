#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""wbn_venc against a stand-in venc and hand-sent statements (no radio, no
camera): what only the process shows. Its rule is tests/venc_test.cpp.
Usage: wbn_venc_test.py <path to wbn_venc>."""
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

venc = {"video0.bitrate": 6000, "outgoing.fec": False, "outgoing.max_payload_size": 3000}  # as someone left it
sets = []       # every /live/set query, in order
answering = True
refuse_fec = False  # venc refuses FEC writes (it does unless the stream is RTP over udp:// or unix://)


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
            if refuse_fec and any(k == "outgoing.fec" for k, _ in pairs):
                code, body = 400, '{"ok":false,"error":{"code":"invalid","message":"fec needs rtp"}}'
            elif pairs and all(k in venc for k, _ in pairs):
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
    global answering, refuse_fec
    srv = http.server.HTTPServer(("127.0.0.1", 0), Venc)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    name = "@wbn-venc-test-%d" % os.getpid()
    err = tempfile.TemporaryFile(mode="w+")
    p = subprocess.Popen([sys.argv[1], "--fec-auto", "--fec-hold-s", "1", "--statement", name, "--venc",
                          "127.0.0.1:%d" % srv.server_port],
                         stdout=subprocess.DEVNULL, stderr=err)

    def log_lines(word):
        err.seek(0)
        return sum(word in line for line in err)
    tx = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)

    def statement(up, cap):
        try:
            tx.sendto(struct.pack("<2sBBIII", b"WN", 1, up, cap, 0, 0), b"\0" + name[1:].encode())
        except OSError:
            pass  # not bound yet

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
              sets[-1] == "video0.bitrate=8000&outgoing.max_payload_size=1400")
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
    finally:
        p.terminate()
        check("stops on SIGTERM", p.wait(timeout=5) == 0)
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
