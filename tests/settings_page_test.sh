#!/bin/sh
# packaging/www/dashboard.html: its own SHA-256 and passphrase key against
# sha256sum, at every phrase length 8..63 (both sides of the 64-byte block
# edge) and with the characters a shell or URL would mangle. Needs node.
command -v node > /dev/null || { echo "skip: no node"; exit 77; }
PAGE=$(cd "$(dirname "$0")/.." && pwd)/packaging/www/dashboard.html
# The documented one-liner, for one phrase, ties the formula to the docs.
want=$(printf 'waybeam-now:%s' 'correct horse battery' | sha256sum | cut -c1-32)
node - "$PAGE" "$want" "$(dirname "$0")/data/phrase_keys.txt" <<'JS'
const [page, want, keys] = process.argv.slice(2);
const src = require("fs").readFileSync(page, "utf8");
eval(src.match(/function sha256hex[\s\S]*?\n}\n/)[0]);
eval(src.match(/const phraseKey = .*/)[0].replace("const phraseKey", "globalThis.phraseKey"));
const ref = p => require("crypto").createHash("sha256").update(`waybeam-now:${p}`).digest("hex").slice(0, 32);
let fail = 0, n = 0;
const check = (p, ok) => { n++; if (!ok) { fail++; console.log("FAIL", JSON.stringify(p)); } };
check("correct horse battery", phraseKey("correct horse battery") === want);
// The values every app checks its own version against.
const rows = require("fs").readFileSync(keys, "utf8").split("\n").filter(l => l && l[0] !== "#");
check("phrase_keys.txt", rows.length === 6);
for (const l of rows) check(l, phraseKey(l.slice(33)) === l.slice(0, 32));
const odd = " \"'\\$`%&=+;|<>~!*#{}";
for (let len = 8; len <= 63; len++)
  for (let t = 0; t < 4; t++) {
    let p = "";
    for (let i = 0; i < len; i++) p += t === 0 ? odd[i % odd.length] : String.fromCharCode(32 + Math.floor(Math.random() * 95));
    check(p, phraseKey(p) === ref(p));
  }
for (const len of [0, 1, 55, 56, 63, 64, 65, 119, 120, 200]) {  // the hash alone
  const b = new Uint8Array(len).map((_, i) => i * 7 + len);
  n++; if (sha256hex(b) !== require("crypto").createHash("sha256").update(b).digest("hex")) { fail++; console.log("FAIL bytes", len); }
}
// The shortfall mode (D37): one restart-class set, only when it changes,
// after any video steps.
eval(src.match(/function steps[\s\S]*?\n}\n/)[0]);
globalThis.venc = {size: "1280x720", fps: 100, mode: 0, stall: false};
const js = v => JSON.stringify(v);
n++; if (js(steps(null, true)) !== js([["outgoing.allowUnixEncoderStall", true]])) { fail++; console.log("FAIL stall on"); }
n++; if (steps(null, false).length || steps(null, null).length) { fail++; console.log("FAIL stall unchanged"); }
const both = steps({w: 1920, h: 1080, fps: 60, mode: 1}, true);
n++; if (both.length !== 4 || js(both[3]) !== js(["outgoing.allowUnixEncoderStall", true])) { fail++; console.log("FAIL stall last"); }
// Low latency (venc 0.91.0, CV610): set last among the video steps, before the
// shortfall mode; never where venc can't (ll null) or when already on.
const p720 = {w: 1280, h: 720, fps: 100, mode: 3};
globalThis.venc = {size: "1280x720", fps: 100, mode: 3, stall: false, ll: false};
n++; if (js(steps(p720, null)) !== js([["video0.lowLatency", true]])) { fail++; console.log("FAIL ll on"); }
const ll = steps({w: 1920, h: 1080, fps: 60, mode: 1}, true);
n++; if (js(ll.slice(-2)) !== js([["video0.lowLatency", true], ["outgoing.allowUnixEncoderStall", true]])) { fail++; console.log("FAIL ll order"); }
for (const v of [null, true]) {
  venc.ll = v;
  n++; if (steps(p720, null).length) { fail++; console.log("FAIL ll", v); }
}
// Each preset picks its own IMX662 mode; 94 needs mode 5 (greyed out on 0.92.0), 50 mode 6 (0.94.0).
eval(src.match(/function pickMode[\s\S]*?\n}\n/)[0]);
eval(src.match(/const PRESETS = [\s\S]*?\];/)[0].replace("const PRESETS", "globalThis.PRESETS"));
const m = (index, fps) => ({index, width: 1920, height: 1080, min_fps: fps, max_fps: fps});
const imx662 = [m(0, 30), m(1, 60), m(2, 90), m(3, 100), m(4, 95), m(5, 94), m(6, 50)];
const wantMode = {"1080p60": 1, "1080p94": 5, "720p94": 5, "720p100": 3, "720p50": 6};
for (const p of PRESETS) check(`mode ${p.id}`, pickMode(imx662, p) === wantMode[p.id]);
check("94 on 0.92.0", pickMode(imx662.slice(0, 5), PRESETS.find(p => p.fps === 94)) === null);
check("50 on 0.93.0", pickMode(imx662.slice(0, 6), PRESETS.find(p => p.fps === 50)) === null);
console.log(`${n - fail}/${n} ok`);
process.exit(fail ? 1 : 0);
JS
