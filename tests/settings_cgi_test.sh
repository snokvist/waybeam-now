#!/bin/sh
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
cp "$CONFS/wbn_rc.conf" "$CONFS/wbn_osd.conf" "$R/etc/waybeam-now/"
for t in ttyS0 ttyS1 ttyS2 ttyS3; do : > "$R/dev/$t"; done
echo "console=ttyS0,115200 root=/dev/mtdblock3" > "$R/proc/cmdline"
: > "$R/usr/share/osd/font_btfl_hd.png"
KEY=0123456789abcdef0123456789ABCDEF
echo "$KEY" > "$R/etc/waybeam-now/psk"
fail=0
get() { ROOT=$R REQUEST_METHOD=GET $SH "$CGI" | sed '1,/^\r*$/d'; }
post() { printf '%s' "$1" | ROOT=$R REQUEST_METHOD=POST CONTENT_LENGTH=${2:-${#1}} $SH "$CGI" | sed '1,/^\r*$/d'; }
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fail=1; fi; }
js() { python3 -I -c "import json,sys; d=json.loads(sys.stdin.read()); print($1)"; }
sums() { cat "$R"/etc/waybeam-now/* | cksum; }

s=$(get)  # shellcheck disable=SC2034 # read inside check's eval
check "GET is JSON, console hidden" '[ "$(printf %s "$s" | js "\",\".join(d[\"uarts\"])")" = "/dev/ttyS1,/dev/ttyS2,/dev/ttyS3" ]'
check "GET: key set, font present, both off" '[ "$(printf %s "$s" | js "d[\"key\"], d[\"osd\"][\"font\"], d[\"rc\"][\"uart\"] + d[\"osd\"][\"uart\"] + \"-\"")" = "True True -" ]'
check "GET never carries the key" '! printf %s "$s" | grep -qi "$KEY"'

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
	'action=key&key=$(touch x)0123456789abcdef0123456' ; do
	r=$(post "$bad")
	check "refused: $bad" '[ "$(printf %s "$r" | js "d[\"ok\"]")" = False ]'
done
r=$(post 'action=key&key=0123456789abcdef0123456789abcdef' 99999)
check "refused: an over-long form" '[ "$(printf %s "$r" | js "d[\"ok\"]")" = False ]'
check "refusals changed no file" '[ "$(sums)" = "$before" ] && [ ! -e x ] && [ ! -e "$R/x" ]'

NEW=fedcba9876543210fedcba9876543210
r=$(post "action=key&key=$NEW")
check "key pasted: saved, 600, not echoed" '[ "$(cat "$R/etc/waybeam-now/psk")" = "$NEW" ] && [ "$(stat -c %a "$R/etc/waybeam-now/psk")" = 600 ] && ! printf %s "$r" | grep -q "$NEW"'
r=$(post 'action=key&generate=1')
g=$(printf %s "$r" | js 'd.get("key","")')
check "key generated: shown once, saved" '[ ${#g} -eq 32 ] && [ "$(cat "$R/etc/waybeam-now/psk")" = "$g" ] && ! get | grep -q "$g"'
exit $fail
