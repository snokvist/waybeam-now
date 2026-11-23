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
cp "$CONFS/wbn_rc.conf" "$CONFS/wbn_osd.conf" "$CONFS/now_link.conf" "$R/etc/waybeam-now/"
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
sums() { cat "$R"/etc/waybeam-now/* | cksum; }

s=$(get)
check "GET is JSON, console hidden" '[ "$(printf %s "$s" | js "\",\".join(d[\"uarts\"])")" = "/dev/ttyS1,/dev/ttyS2,/dev/ttyS3" ]'
check "GET: key set, font present, both off" '[ "$(printf %s "$s" | js "d[\"key\"], d[\"osd\"][\"font\"], d[\"rc\"][\"uart\"] + d[\"osd\"][\"uart\"] + \"-\"")" = "True True -" ]'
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

r=$(post 'action=service&name=osd&enabled=1&uart=%2Fdev%2FttyS2')
check "OSD on ttyS2" '[ "$(printf %s "$r" | js "d[\"ok\"]")" = True ] && grep -qx "UART=\"/dev/ttyS2\"" "$R/etc/waybeam-now/wbn_osd.conf"'
r=$(post 'action=service&name=rc&enabled=1&uart=%2Fdev%2FttyS3&tunnel=1')
check "RC on ttyS3, tunnel only" 'grep -qx "UART=\"/dev/ttyS3\"" "$R/etc/waybeam-now/wbn_rc.conf" && grep -qx "ARGS=\"--bind 10.5.0.1\"" "$R/etc/waybeam-now/wbn_rc.conf"'
check "GET shows it" '[ "$(get | js "d[\"rc\"][\"uart\"], d[\"rc\"][\"tunnel\"]")" = "/dev/ttyS3 True" ]'
post 'action=service&name=rc&enabled=1&uart=%2Fdev%2FttyS3&tunnel=0' > /dev/null
check "tunnel off removes --bind only" 'grep -qx "ARGS=\"\"" "$R/etc/waybeam-now/wbn_rc.conf"'
post 'action=service&name=rc&enabled=0' > /dev/null
check "RC off empties UART" 'grep -qx "UART=\"\"" "$R/etc/waybeam-now/wbn_rc.conf"'

before=$(sums)
for bad in \
	'action=service&name=rc&enabled=1&uart=%2Fdev%2FttyS2' \
	'action=service&name=rc&enabled=1&uart=%2Fdev%2FttyS0' \
	'action=service&name=rc&enabled=1&uart=%2Fetc%2Fpasswd' \
	'action=service&name=rc&enabled=1&uart=%2Fdev%2FttyS3%22%3Btouch%20x' \
	'action=service&name=rc&enabled=1&uart=/dev/ttyS3;touch x' \
	'action=service&name=evil&enabled=1&uart=%2Fdev%2FttyS3' \
	'action=service&name=..%2Frc&enabled=0' \
	'action=reboot' \
	'action=key&key=abc' \
	'action=key&key=0123456789abcdef0123456789abcdefAA' \
	'action=key&key=0123456789abcdef0123456789abcde%3B' \
	'action=key&key=$(touch x)0123456789abcdef0123456' \
	'action=key&generate=1' \
	'action=service&name=rc&enabled=1&uart=/dev/ttyS[2$(touch${IFS}x)]' \
	'action=service&name=rc&enabled=1&uart=%2Fdev%2FttyS[23]' \
	'action=service&name=rc&enabled=1&uart=%2Fdev%2FttyS.' \
	'action=txpwr&qdb=12' \
	'action=txpwr&qdb=-128' \
	'action=txpwr&qdb=-0' \
	'action=txpwr&qdb=-40%3Breboot' \
	'action=txpwr&qdb=-40;reboot' \
	'action=txpwr&qdb=' \
	'action=txpwr' \
	'action=service&name=rc&enabled=1&uart=udp' ; do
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
check "refusals changed no file" '[ "$(sums)" = "$before" ] && [ ! -e x ] && [ ! -e "$R/x" ]'

sed -i 's/^ARGS=.*/ARGS="--bind 10.5.0.10 --stats-s 5"/' "$R/etc/waybeam-now/wbn_rc.conf"
post 'action=service&name=rc&enabled=1&uart=%2Fdev%2FttyS3&tunnel=0' > /dev/null
check "tunnel off keeps --bind 10.5.0.10 and other options" 'grep -qx "ARGS=\"--bind 10.5.0.10 --stats-s 5\"" "$R/etc/waybeam-now/wbn_rc.conf"'
sed -i 's/^ARGS=.*/ARGS="--grid 60x22" # INAV/' "$R/etc/waybeam-now/wbn_osd.conf"
before=$(sums)
r=$(post 'action=service&name=osd&enabled=0')
check "refused: an operator ARGS line not in plain form, no file changed" 'okis "$r" False && [ "$(sums)" = "$before" ]'
printf 'ARGS="--x\n--y"\n' >> "$R/etc/waybeam-now/wbn_osd.conf"
before=$(sums)
r=$(post 'action=service&name=osd&enabled=0')
check "refused: a multi-line ARGS value, no file changed" 'okis "$r" False && [ "$(sums)" = "$before" ]'
sed -i '/^ARGS="--x$/d; /^--y"$/d' "$R/etc/waybeam-now/wbn_osd.conf"
sed -i 's/^ARGS=.*/ARGS="--grid 60x22;reboot"/' "$R/etc/waybeam-now/wbn_osd.conf"
before=$(sums)
r=$(post 'action=service&name=osd&enabled=0')
check "refused: unsafe ARGS kept, UART untouched" 'okis "$r" False && [ "$(sums)" = "$before" ]'
sed -i 's/^ARGS=.*/ARGS=""/' "$R/etc/waybeam-now/wbn_osd.conf"

r=$(HOST=waybeam.local post 'action=service&name=rc&enabled=0')
check "a .local name may save" 'okis "$r" True'

O=$R/etc/waybeam-now/wbn_osd.conf
r=$(post 'action=service&name=osd&enabled=1&uart=udp&tunnel=1')
check "OSD on UDP: MSP_UDP 14653, no UART, tunnel only" 'okis "$r" True && grep -qx "UART=\"\"" "$O" && grep -qx "MSP_UDP=\"14653\"" "$O" && grep -qx "ARGS=\"--bind 10.5.0.1\"" "$O"'
check "GET shows it" '[ "$(get | js "d[\"osd\"][\"udp\"], d[\"osd\"][\"uart\"] + \"-\", d[\"osd\"][\"tunnel\"]")" = "14653 - True" ]'
sed -i 's/^MSP_UDP=.*/MSP_UDP="5005"/' "$O"
post 'action=service&name=osd&enabled=1&uart=udp&tunnel=1' > /dev/null
check "a hand-set port is kept" 'grep -qx "MSP_UDP=\"5005\"" "$O"'
post 'action=service&name=osd&enabled=1&uart=%2Fdev%2FttyS2&tunnel=0' > /dev/null
check "a UART clears MSP_UDP and the tunnel" 'grep -qx "UART=\"/dev/ttyS2\"" "$O" && grep -qx "MSP_UDP=\"\"" "$O" && grep -qx "ARGS=\"\"" "$O"'
sed -i '/^MSP_UDP=/d' "$O"
r=$(post 'action=service&name=osd&enabled=1&uart=udp&tunnel=0')
check "a conf from before MSP_UDP gains the line once" 'okis "$r" True && [ "$(grep -c "^MSP_UDP=\"14653\"$" "$O")" = 1 ] && grep -qx "UART=\"\"" "$O"'
sed -i '/^MSP_UDP=/d' "$O"; printf %s "$(cat "$O")" > "$O.t" && mv "$O.t" "$O"
post 'action=service&name=osd&enabled=1&uart=udp' > /dev/null
check "...also after a last line with no newline" 'grep -qx "ARGS=\"\"" "$O" && grep -qx "MSP_UDP=\"14653\"" "$O"'
post 'action=service&name=osd&enabled=0' > /dev/null
check "OSD off clears UART and MSP_UDP" 'grep -qx "UART=\"\"" "$O" && grep -qx "MSP_UDP=\"\"" "$O"'
check "the RC conf gains no MSP_UDP" '! grep -q MSP_UDP "$R/etc/waybeam-now/wbn_rc.conf"'
for v in 99999 '14653;reboot' 0; do
	sed -i "s/^MSP_UDP=.*/MSP_UDP=\"$v\"/" "$O"
	before=$(sums)
	r=$(post 'action=service&name=osd&enabled=1&uart=udp')
	check "refused: MSP_UDP=$v by hand, no file changed" 'okis "$r" False && [ "$(sums)" = "$before" ]'
done
sed -i 's/^MSP_UDP=.*/MSP_UDP=""/' "$O"

NEW=fedcba9876543210fedcba9876543210
: > "$R/etc/waybeam-now/psk.new"; chmod 644 "$R/etc/waybeam-now/psk.new"
r=$(post "action=key&key=$NEW")
check "key pasted (over a stale 644 psk.new): saved, 600, not echoed" '[ "$(cat "$R/etc/waybeam-now/psk")" = "$NEW" ] && [ "$(stat -c %a "$R/etc/waybeam-now/psk")" = 600 ] && ! printf %s "$r" | grep -q "$NEW"'
check "GET never carries the new key" '! get | grep -qi "$NEW"'
exit $fail
