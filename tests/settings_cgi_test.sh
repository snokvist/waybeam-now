#!/bin/sh
# shellcheck disable=SC2016,SC2034,SC2329,SC1007 # checks are strings run by eval
# packaging/www/cgi-bin/settings against a scratch root: every action, and
# every malformed input refused with no file changed. Runs under the shell
# given as $1 (default sh), e.g. "busybox sh" for the camera's ash.
set -u
SH=${1:-sh}
CGI=$(cd "$(dirname "$0")/.." && pwd)/packaging/www/cgi-bin/settings
CONFS=$(cd "$(dirname "$0")/.." && pwd)/packaging
R=$(mktemp -d)
trap 'rm -rf "$R"' EXIT
mkdir -p "$R/etc/waybeam-now" "$R/dev" "$R/proc" "$R/tmp" "$R/usr/share/osd"
cp "$CONFS/wbn_rc.conf" "$CONFS/wbn_osd.conf" "$CONFS/now_link.conf" "$CONFS/wbn_venc.conf" "$R/etc/waybeam-now/"
for t in ttyS0 ttyS1 ttyS2 ttyS3; do : > "$R/dev/$t"; done
echo "console=ttyS0,115200 root=/dev/mtdblock3" > "$R/proc/cmdline"
: > "$R/usr/share/osd/font_btfl_hd.png"
KEY=0123456789abcdef0123456789ABCDEF
echo "$KEY" > "$R/etc/waybeam-now/psk"
fail=0
get() { ROOT=$R REQUEST_METHOD=GET $SH "$CGI" | sed '1,/^\r*$/d'; }
# A POST from the camera's own page: Origin http://192.168.2.50 (venc, :80).
post() { printf '%s' "$1" | ROOT=$R REQUEST_METHOD=POST CONTENT_LENGTH=${2:-${#1}} HTTP_HOST=${HOST:-192.168.2.50}:8096 \
	HTTP_ORIGIN=${ORIGIN-http://${HOST:-192.168.2.50}} HTTP_REFERER=${REFERER:-} $SH "$CGI" | sed '1,/^\r*$/d'; }
okis() { [ "$(printf %s "$1" | js "d[\"ok\"]")" = "$2" ]; }
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fail=1; fi; }
js() { python3 -I -c "import json,sys; d=json.loads(sys.stdin.read()); print($1)"; }
sums() { cat "$R"/etc/waybeam-now/* "$R"/etc/waybeam-now/state/* 2>/dev/null | cksum; }

s=$(get)
check "GET is JSON, console hidden" '[ "$(printf %s "$s" | js "\",\".join(d[\"uarts\"])")" = "/dev/ttyS1,/dev/ttyS2,/dev/ttyS3" ]'
check "GET: key set, font present, mode manual (no wbn_mode.conf)" '[ "$(printf %s "$s" | js "d[\"key\"], d[\"osd\"][\"font\"], d[\"mode\"], d[\"uart\"] + \"-\"")" = "True True manual -" ]'
check "GET never carries the key" '! printf %s "$s" | grep -qi "$KEY"'

check "GET: the link's TX power, from now_link.conf" '[ "$(printf %s "$s" | js "d[\"txpwr_qdb\"]")" = -48 ]'
r=$(post 'action=txpwr&qdb=-40')
check "TX power -40 saved" 'okis "$r" True && grep -qx "TXPWR_QDB=\"-40\"" "$R/etc/waybeam-now/now_link.conf"'
check "GET shows it" '[ "$(get | js "d[\"txpwr_qdb\"]")" = -40 ]'
post 'action=txpwr&qdb=0' > /dev/null
check "TX power 0 (the chip default) saved" 'grep -qx "TXPWR_QDB=\"0\"" "$R/etc/waybeam-now/now_link.conf"'
N=$R/etc/waybeam-now/now_link.conf
sed -i '/^TXPWR_QDB=/d' "$N"
r=$(post 'action=txpwr&qdb=-20')
check "an older now_link.conf gains TXPWR_QDB once" 'okis "$r" True && [ "$(grep -c "^TXPWR_QDB=" "$N")" = 1 ] && grep -qx "TXPWR_QDB=\"-20\"" "$N"'
sed -i '/^TXPWR_QDB=/d' "$N"
before=$(sums)
r=$(post 'action=txpwr&qdb=-40%3Breboot')
check "...but a bad value is still refused, no line added" 'okis "$r" False && [ "$(sums)" = "$before" ]'
echo 'TXPWR_QDB="0"' >> "$N"

C=$R/etc/waybeam-now/state/cap
check "GET: the link mode, AUTO 50 with no state/cap" '[ "$(get | js "d[\"link_kbps\"]")" = auto ]'
r=$(post 'action=linkmode&kbps=12000')
check "link mode 12000 saved to state/cap" 'okis "$r" True && [ "$(cat "$C")" = 12000 ]'
check "GET shows it" '[ "$(get | js "d[\"link_kbps\"]")" = 12000 ]'
echo 9000 > "$C"
check "GET: a cap that is not a mode reads AUTO 50" '[ "$(get | js "d[\"link_kbps\"]")" = auto ]'
echo auto100 > "$C"
check "GET: a stored auto100 (mode 4's old name) reads AUTO 50" '[ "$(get | js "d[\"link_kbps\"]")" = auto ]'
r=$(post 'action=linkmode&kbps=4000')
check "link mode 4000 (range, D44) saved and shown" 'okis "$r" True && [ "$(cat "$C")" = 4000 ] && [ "$(get | js "d[\"link_kbps\"]")" = 4000 ]'
r=$(post 'action=linkmode&kbps=auto60')
check "link mode auto60 (AUTO 60, D46) saved and shown" 'okis "$r" True && [ "$(cat "$C")" = auto60 ] && [ "$(get | js "d[\"link_kbps\"]")" = auto60 ]'
r=$(post 'action=linkmode&kbps=auto50')
check "auto50 is not a mode" 'okis "$r" False && [ "$(cat "$C")" = auto60 ]'
post 'action=linkmode&kbps=8000' > /dev/null
check "link mode 8000 saved" '[ "$(cat "$C")" = 8000 ] && [ ! -e "$C.new" ]'

V=$R/etc/waybeam-now/wbn_venc.conf
check "GET: FEC auto, from wbn_venc.conf" '[ "$(get | js "d[\"fec\"]")" = auto ]'
r=$(post 'action=fec&fec=keep')
check "FEC keep saved, and said" 'okis "$r" True && grep -qx "FEC=\"keep\"" "$V" && [ "$(printf %s "$r" | js "d[\"msg\"]")" = "FEC: keep" ]'
check "GET shows it" '[ "$(get | js "d[\"fec\"]")" = keep ]'
post 'action=fec&fec=auto' > /dev/null
check "FEC auto saved" 'grep -qx "FEC=\"auto\"" "$V" && [ "$(grep -c "^FEC=" "$V")" = 1 ]'
mv "$V" "$V.off"
before=$(sums)
r=$(post 'action=fec&fec=keep')
check "refused: wbn_venc not installed, no file changed; GET has no fec" 'okis "$r" False && [ "$(sums)" = "$before" ] && [ "$(get | js "\"fec\" in d")" = False ]'
mv "$V.off" "$V"

# D43: the live path, through a stand-in wget (the CGI runs none under ROOT
# without WGET, so the runs above told no now_link anything).
FW=$R/fake-wget
cat > "$FW" << EOF
#!/bin/sh
echo "\$*" >> "$R/wget.log"
[ -f "$R/wget.fail" ] && exit 1
case "\$*" in *mode\?kbps=*) [ -f "$R/wget.nomode" ] && exit 1 ;; esac
case "\$*" in *txpwr\?max=* | *qdb=auto*) [ -f "$R/wget.old" ] && exit 1 ;; *8093/live) cat "$R/wget.out" 2> /dev/null; exit 0 ;; esac
case "\$*" in
*/api/v1/record/* | */api/v1/live/set*) echo '{"ok":true,"data":{}}' ;;
*qdb=-60*) echo 0 ;; *txpwr*) echo -40 ;; *) echo from the next frame ;;
esac
EOF
chmod +x "$FW"
check "no wget before WGET is given" '[ ! -e "$R/wget.log" ]'
export WGET="$FW"
echo '{"up":true,"jp":"idle","cap":8000,"width":20,"widths":[20,10]}' > "$R/wget.out"
r=$(post 'action=linkmode&kbps=12000')
check "link mode live: now_link told on 127.0.0.1, which keeps it itself, no restart" 'okis "$r" True && [ "$(printf %s "$r" | js "d.get(\"live\")")" = True ] && grep -q "http://127.0.0.1:8093/mode?kbps=12000" "$R/wget.log" && [ "$(cat "$C")" = 8000 ]'
rm "$R/wget.out"
r=$(post 'action=txpwr&qdb=-40')
check "TX power live: the applied offset in the reply, saved" 'okis "$r" True && [ "$(printf %s "$r" | js "d.get(\"live\")")" = True ] && printf %s "$r" | grep -q "offset -40 qdB" && grep -qx "TXPWR_QDB=\"-40\"" "$N"'
: > "$R/wget.fail"
r=$(post 'action=txpwr&qdb=-20')
check "now_link not answering: saved, the restart instead" 'okis "$r" True && [ "$(printf %s "$r" | js "d.get(\"live\")")" = None ] && grep -qx "TXPWR_QDB=\"-20\"" "$N"'
r=$(post 'action=linkmode&kbps=8000')
check "...and for the link mode" 'okis "$r" True && [ "$(printf %s "$r" | js "d.get(\"live\")")" = None ] && [ "$(cat "$C")" = 8000 ]'
rm -f "$R/wget.fail"
r=$(post 'action=txpwr&qdb=-60')
check "a chip that takes less than asked (0: no runtime control) is said so" 'okis "$r" True && printf %s "$r" | grep -q "took 0 qdB of the -60"'
post 'action=txpwr&qdb=-40' > /dev/null

# D52: the limit. The one in force is now_link's word; the conf is written, and read by the init script.
r=$(post 'action=txmax&qdb=-44')
check "limit: saved and told, the saved power left as it was" 'okis "$r" True && grep -qx "TXPWR_MAX_QDB=\"-44\"" "$N" && grep -qx "TXPWR_QDB=\"-40\"" "$N" && grep -q "txpwr?max=-44" "$R/wget.log"'
echo '{"up":true,"txq":-44,"txm":-44}' > "$R/wget.out"
check "GET shows it, and what is on air" '[ "$(get | js "d[\"txpwr_max\"], d[\"txpwr_qdb\"], d[\"txpwr_now\"]")" = "-44 -40 -44" ]'
for x in '' '&trial_s=20' '&flight=1'; do r=$(post "action=txpwr&qdb=-43$x"); check "a power over it refused ($x)" 'okis "$r" False && printf %s "$r" | grep -q "over the camera.s limit" && grep -qx "TXPWR_QDB=\"-40\"" "$N"'; done
r=$(post 'action=txpwr&qdb=-44')
check "the limit itself taken" 'okis "$r" True && grep -qx "TXPWR_QDB=\"-44\"" "$N"'
for x in 1 -128 '' x '-4%3B'; do r=$(post "action=txmax&qdb=$x"); check "limit '$x' refused" 'okis "$r" False && grep -qx "TXPWR_MAX_QDB=\"-44\"" "$N"'; done
for x in '&trial_s=20' '&flight=1'; do r=$(post "action=txpwr&qdb=auto$x"); check "auto is no trial ($x)" 'okis "$r" False && grep -qx "TXPWR_QDB=\"-44\"" "$N"'; done
r=$(post 'action=txpwr&qdb=auto')
check "auto: told and saved, under a limit too" 'okis "$r" True && grep -qx "TXPWR_QDB=\"auto\"" "$N" && [ "$(get | js "d[\"txpwr_qdb\"]")" = auto ]'
rm "$R/wget.out"
r=$(post 'action=txpwr&qdb=-44')
echo 1500 > "$C"
touch "$R/wget.nomode"  # the running link refuses: nothing is written or restarted, and the page says why
no() { W=$4; echo "$1" > "$R/wget.out"; r=$(post "action=linkmode&kbps=$2"); check "$3: refused, the saved mode kept" 'okis "$r" False && printf %s "$r" | grep -q "$W" && [ "$(cat "$C")" = 1500 ]'; }
no '{"up":true,"jp":"idle","cap":1500,"width":10,"widths":[20,10]}' 8000 "to the other width with a ground linked" "a ground is linked"
no '{"up":false,"jp":"idle","cap":1500,"width":10,"widths":[20,10]}' 8000 "the same in a short fade" "was a moment ago"
no '{"up":false,"jp":"trial","cap":1500,"width":10,"widths":[20,10]}' 1500 "a mode while both ends change" "not now"
no '{"up":false,"jp":"idle","auto":true,"cap":4000,"width":20,"widths":[20]}' 1500 "1500 on an adapter without 10 MHz" "no 10 MHz"
rm "$R/wget.nomode"
r=$(post 'action=linkmode&kbps=1500')
check "to 10 MHz with no ground: the link takes and keeps it" 'okis "$r" True && [ "$(printf %s "$r" | js "d.get(\"live\")")" = True ] && grep -q "/mode?kbps=1500" "$R/wget.log"'
rm "$R/wget.out"
touch "$R/wget.old"  # it knows no limit and no auto
r=$(post 'action=txpwr&qdb=auto')
check "an older now_link: auto refused, not saved" 'okis "$r" False && grep -qx "TXPWR_QDB=\"-44\"" "$N"'
r=$(post 'action=txmax&qdb=-50')
check "...a limit saved, said not to be in force, and GET shows none" 'okis "$r" True && printf %s "$r" | grep -q "not taken" && grep -qx "TXPWR_MAX_QDB=\"-50\"" "$N" && [ "$(get | js "d[\"txpwr_max\"], d[\"txpwr_now\"]")" = "None None" ]'
rm "$R/wget.old"
sed -i '/TXPWR_MAX_QDB=/d' "$N"; printf 'LAST=1' >> "$N"
r=$(post 'action=txmax&qdb=-44')
check "an older conf: a line of its own" 'okis "$r" True && [ "$(tail -n 2 "$N" | tr "\n" ,)" = "LAST=1,TXPWR_MAX_QDB=\"-44\"," ]'
sed -i '/^LAST=1$/d' "$N"
r=$(post 'action=txmax&qdb=none')
check "no limit" 'okis "$r" True && grep -qx "TXPWR_MAX_QDB=\"\"" "$N" && grep -q "txpwr?max=none" "$R/wget.log"'
post 'action=txpwr&qdb=-40' > /dev/null

# D51, wbn_set's: a trial is live only; flight=1 is live, then saved. Neither ever restarts the link.
: > "$R/wget.log"
r=$(post 'action=txpwr&qdb=-41&trial_s=20')
check "trial: now_link told, nothing saved" 'okis "$r" True && grep -q "txpwr?qdb=-41&trial_s=20" "$R/wget.log" && grep -qx "TXPWR_QDB=\"-40\"" "$N"'
r=$(post 'action=txpwr&qdb=-60&trial_s=20')
check "trial on a chip with no runtime control: refused" 'okis "$r" False && grep -qx "TXPWR_QDB=\"-40\"" "$N"'
r=$(post 'action=txpwr&qdb=-41&flight=1')
check "flight: live and saved" 'okis "$r" True && grep -qx "TXPWR_QDB=\"-41\"" "$N"'
: > "$R/wget.fail"
r=$(post 'action=txpwr&qdb=-42&trial_s=20'); r2=$(post 'action=txpwr&qdb=-42&flight=1')
check "now_link not answering: both refused, nothing saved" 'okis "$r" False && okis "$r2" False && grep -qx "TXPWR_QDB=\"-41\"" "$N"'
rm "$R/wget.fail"
for s in 0 61 x -1 020; do r=$(post "action=txpwr&qdb=-42&trial_s=$s"); check "trial_s=$s refused" 'okis "$r" False'; done
post 'action=txpwr&qdb=-40' > /dev/null
r=$(post 'action=fec&fec=on')
check "FEC on: keep, and venc's own set" 'okis "$r" True && [ "$(get | js "d[\"fec\"]")" = keep ] && grep -q "outgoing.fec=true" "$R/wget.log"'
r=$(post 'action=fec&fec=off')
check "FEC off" 'okis "$r" True && grep -q "outgoing.fec=false" "$R/wget.log"'
post 'action=fec&fec=auto' > /dev/null

# Recording: venc records to the first FAT mount under /mnt; RECORD_BOOT for S99.
check "GET with no card: card null, rec_boot false" '[ "$(get | js "d[\"card\"], d[\"rec_boot\"]")" = "None False" ]'
r=$(post 'action=record&on=1')
check "record with no card: refused, venc not asked" 'okis "$r" False && ! grep -q record "$R/wget.log"'
mkdir -p "$R/mnt/sda1"
printf '/dev/root / squashfs ro 0 0\n/dev/mmcblk0p9 /boot vfat rw 0 0\n/dev/sda1 /mnt/sda1 vfat rw 0 0\n' > "$R/proc/mounts"
check "GET: the card is the FAT mount under /mnt, with its space" '[ "$(get | js "d[\"card\"][\"dir\"], d[\"card\"][\"free_mb\"] >= 0 < d[\"card\"][\"total_mb\"]")" = "/mnt/sda1 True" ]'
r=$(post 'action=record&on=1')
check "record on: venc asked to record to the card" 'okis "$r" True && grep -q "http://127.0.0.1/api/v1/record/start?dir=/mnt/sda1" "$R/wget.log"'
r=$(post 'action=record&on=0')
check "record off: venc asked to stop" 'okis "$r" True && grep -q "http://127.0.0.1/api/v1/record/stop" "$R/wget.log"'
: > "$R/wget.fail"
r=$(post 'action=record&on=1')
check "venc refusing (non-2xx: wget fails): said so" 'okis "$r" False && printf %s "$r" | grep -q "refused or did not answer"'
rm "$R/wget.fail"
r=$(post 'action=recboot&on=1')
check "record from power-on: RECORD_BOOT yes, GET shows it" 'okis "$r" True && grep -qx "RECORD_BOOT=\"yes\"" "$V" && [ "$(get | js "d[\"rec_boot\"]")" = True ]'
post 'action=recboot&on=0' > /dev/null
check "...and off again" 'grep -qx "RECORD_BOOT=\"no\"" "$V"'
before=$(sums)
r=$(post 'action=recboot&on=2'); r2=$(post 'action=record&on=yes')
check "refused: on not 0 or 1, no file changed" 'okis "$r" False && okis "$r2" False && [ "$(sums)" = "$before" ]'
unset WGET

M=$R/etc/waybeam-now/wbn_mode.conf
RCC=$R/etc/waybeam-now/wbn_rc.conf
r=$(post 'action=mode&mode=wbnow&tunnel=1')
check "wbnow: written (the file created), RC tunnel only" 'okis "$r" True && grep -qx "MODE=\"wbnow\"" "$M" && grep -qx "UART=\"\"" "$M" && grep -qx "ARGS=\"--bind 10.5.0.1\"" "$RCC"'
check "GET shows it" '[ "$(get | js "d[\"mode\"], d[\"uart\"] + \"-\", d[\"rc\"][\"tunnel\"]")" = "wbnow - True" ]'
r=$(post 'action=mode&mode=fc&uart=%2Fdev%2FttyS2&tunnel=0')
check "fc on ttyS2, tunnel off removes --bind only" 'okis "$r" True && grep -qx "MODE=\"fc\"" "$M" && grep -qx "UART=\"/dev/ttyS2\"" "$M" && grep -qx "ARGS=\"\"" "$RCC"'
r=$(post 'action=mode&mode=mixed&uart=%2Fdev%2FttyS3')
check "mixed on ttyS3" 'okis "$r" True && grep -qx "MODE=\"mixed\"" "$M" && grep -qx "UART=\"/dev/ttyS3\"" "$M"'
r=$(post 'action=mode&mode=off')
check "off clears the UART" 'okis "$r" True && grep -qx "MODE=\"off\"" "$M" && grep -qx "UART=\"\"" "$M"'
check "the per-service confs keep their UART lines" 'grep -qx "UART=\"\"" "$RCC" && grep -qx "UART=\"\"" "$R/etc/waybeam-now/wbn_osd.conf"'
printf %s 'MODE="off"' > "$M"  # a last line with no newline, and no UART line
r=$(post 'action=mode&mode=fc&uart=%2Fdev%2FttyS1')
check "a hand-made wbn_mode.conf gains UART on its own line" 'okis "$r" True && grep -qx "MODE=\"fc\"" "$M" && grep -qx "UART=\"/dev/ttyS1\"" "$M" && [ "$(wc -l < "$M")" = 2 ]'

before=$(sums)
for bad in \
	'action=mode&mode=fc' \
	'action=mode&mode=mixed&uart=%2Fdev%2FttyS0' \
	'action=mode&mode=fc&uart=%2Fetc%2Fpasswd' \
	'action=mode&mode=fc&uart=%2Fdev%2FttyS3%22%3Btouch%20x' \
	'action=mode&mode=fc&uart=/dev/ttyS3;touch x' \
	'action=mode&mode=fc&uart=/dev/ttyS[2$(touch${IFS}x)]' \
	'action=mode&mode=fc&uart=%2Fdev%2FttyS[23]' \
	'action=mode&mode=fc&uart=%2Fdev%2FttyS.' \
	'action=mode&mode=manual' \
	'action=mode&mode=wbnow%3Breboot' \
	'action=mode&mode=' \
	'action=mode' \
	'action=service&name=rc&enabled=1&uart=%2Fdev%2FttyS3' \
	'action=reboot' \
	'action=key&key=abc' \
	'action=key&key=0123456789abcdef0123456789abcdefAA' \
	'action=key&key=0123456789abcdef0123456789abcde%3B' \
	'action=key&key=$(touch x)0123456789abcdef0123456' \
	'action=key&generate=1' \
	'action=txpwr&qdb=12' \
	'action=txpwr&qdb=-128' \
	'action=txpwr&qdb=-0' \
	'action=txpwr&qdb=-40%3Breboot' \
	'action=txpwr&qdb=-40;reboot' \
	'action=txpwr&qdb=' \
	'action=txpwr' \
	'action=linkmode&kbps=9000' \
	'action=linkmode&kbps=5000' \
	'action=linkmode&kbps=04000' \
	'action=linkmode&kbps=08000' \
	'action=linkmode&kbps=12000%3Breboot' \
	'action=linkmode&kbps=12000;reboot' \
	'action=linkmode&kbps=' \
	'action=linkmode' \
	'action=fec&fec=1' \
	'action=fec&fec=auto%3Breboot' \
	'action=fec&fec=' \
	'action=fec' ; do
	r=$(post "$bad")
	check "refused: $bad" '[ "$(printf %s "$r" | js "d[\"ok\"]")" = False ]'
done
r=$(post 'action=key&key=0123456789abcdef0123456789abcdef' 99999)
check "refused: an over-long form" 'okis "$r" False'
r=$(ORIGIN=http://evil.example post 'action=key&key=0123456789abcdef0123456789abcdef')
check "refused: another site's Origin" 'okis "$r" False'
r=$(ORIGIN= REFERER=http://evil.example/x post 'action=key&key=0123456789abcdef0123456789abcdef')
check "refused: another site's Referer (text/plain form)" 'okis "$r" False'
r=$(ORIGIN= post 'action=key&key=0123456789abcdef0123456789abcdef')
check "refused: neither Origin nor Referer" 'okis "$r" False'
r=$(ORIGIN=http://192.168.2.50:8096 post 'action=key&key=0123456789abcdef0123456789abcdef')
check "refused: the CGI's own port as Origin" 'okis "$r" False'
r=$(HOST=evil.example post 'action=key&key=0123456789abcdef0123456789abcdef')
check "refused: a rebound name (Host and Origin agree)" 'okis "$r" False'
r=$(ORIGIN=http://evil.example post 'action=mode&mode=off')
check "refused: another site's Origin for a mode" 'okis "$r" False'
check "refusals changed no file" '[ "$(sums)" = "$before" ] && [ ! -e x ] && [ ! -e "$R/x" ]'

sed -i 's/^ARGS=.*/ARGS="--bind 10.5.0.10 --stats-s 5"/' "$RCC"
post 'action=mode&mode=wbnow&tunnel=0' > /dev/null
check "tunnel off keeps --bind 10.5.0.10 and other options" 'grep -qx "ARGS=\"--bind 10.5.0.10 --stats-s 5\"" "$RCC"'
post 'action=mode&mode=wbnow&tunnel=1&sticks=0' > /dev/null
check "sticks off: --no-sticks beside the tunnel bind and the rest" 'grep -qx "ARGS=\"--bind 10.5.0.10 --stats-s 5 --bind 10.5.0.1 --no-sticks\"" "$RCC"'
post 'action=mode&mode=wbnow&tunnel=1&sticks=0' > /dev/null
check "sticks off twice: one --no-sticks" 'grep -qx "ARGS=\"--bind 10.5.0.10 --stats-s 5 --bind 10.5.0.1 --no-sticks\"" "$RCC"'
check "GET shows sticks off, tunnel on" '[ "$(get | js "d[\"rc\"][\"sticks\"], d[\"rc\"][\"tunnel\"]")" = "False True" ]'
post 'action=mode&mode=wbnow&tunnel=1&sticks=1' > /dev/null
check "sticks on removes only --no-sticks" 'grep -qx "ARGS=\"--bind 10.5.0.10 --stats-s 5 --bind 10.5.0.1\"" "$RCC" && [ "$(get | js "d[\"rc\"][\"sticks\"]")" = True ]'
sed -i 's/^ARGS=.*/ARGS="--no-sticks --no-sticks --stats-s 5"/' "$RCC"
post 'action=mode&mode=wbnow&tunnel=0&sticks=1' > /dev/null
check "sticks on clears a hand-doubled --no-sticks" 'grep -qx "ARGS=\"--stats-s 5\"" "$RCC"'
sed -i 's/^ARGS=.*/ARGS="--stats-s 5" # hand/' "$RCC"
before=$(sums)
r=$(post 'action=mode&mode=off')
check "refused: an RC ARGS line not in plain form, no file changed" 'okis "$r" False && [ "$(sums)" = "$before" ]'
sed -i 's/^ARGS=.*/ARGS="--stats-s 5;reboot"/' "$RCC"
before=$(sums)
r=$(post 'action=mode&mode=off')
check "refused: unsafe RC ARGS kept, nothing written" 'okis "$r" False && [ "$(sums)" = "$before" ]'
sed -i 's/^ARGS=.*/ARGS=""/' "$RCC"
printf 'MODE="off"\nUART="/dev/ttyS1" # hand\n' > "$M"
before=$(sums)
r=$(post 'action=mode&mode=wbnow')
check "refused: a wbn_mode.conf line not in plain form, no file changed" 'okis "$r" False && [ "$(sums)" = "$before" ]'
printf 'MODE="off"\nUART=""\n' > "$M"
r=$(HOST=waybeam.local post 'action=mode&mode=off')
check "a .local name may save" 'okis "$r" True'
rm "$R/etc/waybeam-now/wbn_osd.conf"
before=$(sums)
r=$(post 'action=mode&mode=wbnow')
check "refused: wbn_osd not installed, no file changed" 'okis "$r" False && [ "$(sums)" = "$before" ]'
check "GET without wbn_osd: no osd entry" '[ "$(get | js "\"osd\" in d")" = False ]'
cp "$CONFS/wbn_osd.conf" "$R/etc/waybeam-now/"

NEW=fedcba9876543210fedcba9876543210
: > "$R/etc/waybeam-now/psk.new"; chmod 644 "$R/etc/waybeam-now/psk.new"
r=$(post "action=key&key=$NEW")
check "key pasted (over a stale 644 psk.new): saved, 600, not echoed" '[ "$(cat "$R/etc/waybeam-now/psk")" = "$NEW" ] && [ "$(stat -c %a "$R/etc/waybeam-now/psk")" = 600 ] && ! printf %s "$r" | grep -q "$NEW"'
check "GET never carries the new key" '! get | grep -qi "$NEW"'
exit $fail
