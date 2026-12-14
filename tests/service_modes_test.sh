#!/bin/sh
# packaging/wbn-service (S97wbn-rc, S98wbn-osd, S97wbn-venc) against a scratch directory
# and stand-in programs that record their arguments: what each camera control
# mode (wbn_mode.conf) starts, and MODE=manual / no file as before the modes.
set -u
PKG=$(cd "$(dirname "$0")/.." && pwd)/packaging
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
mkdir -p "$T/etc" "$T/bin" "$T/tmp"
cp "$PKG/wbn_osd.conf" "$PKG/wbn_rc.conf" "$T/etc/"
: > "$T/font.png"
sed -i "s|^FONT=.*|FONT=$T/font.png|; s|^ARGS=.*|ARGS=\"--grid 60x22\"|" "$T/etc/wbn_osd.conf"
sed -i 's|^ARGS=.*|ARGS="--bind 10.5.0.1"|' "$T/etc/wbn_rc.conf"
cp "$PKG/wbn_venc.conf" "$T/etc/"
for n in wbn_rc wbn_osd wbn_venc; do printf '#!/bin/sh\necho "%s $*" >> %s/args\nexit 2\n' "$n" "$T" > "$T/bin/$n"; chmod 755 "$T/bin/$n"; done
for s in S97wbn-rc S98wbn-osd S97wbn-venc; do
	sed -e "s|\([=\"]\)/tmp/|\1$T/tmp/|g" "$PKG/wbn-service" | sed -e "s|^DIR=.*|DIR=$T/etc|" -e "s|^DAEMON=.*|DAEMON=$T/bin/\$NAME|" > "$T/$s"
done
fail=0
SVC="S97wbn-rc S98wbn-osd"
# Start those; the recorded arguments, sorted, with $T as T.
run() {
	rm -f "$T/args" "$T"/tmp/*
	for s in $SVC; do sh "$T/$s" start > /dev/null; done
	i=0
	while [ $i -lt 20 ] && [ "$(cat "$T/args" 2>/dev/null | wc -l)" -lt "$1" ]; do sleep 0.1; i=$((i + 1)); done
	sleep 0.2
	sort "$T/args" 2>/dev/null | sed "s|$T|T|g" | tr '\n' '|'
}
expect() {
	got=$(run "$2")
	if [ "$got" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: $got"; fail=1; fi
}
mode() { printf 'MODE="%s"\nUART="%s"\n' "$1" "$2" > "$T/etc/wbn_mode.conf"; }

expect "no wbn_mode.conf, confs unset: nothing" 0 ""
mode wbnow ""
expect "wbnow: rc --osd, osd local and on 53x20 after ARGS" 2 \
	"wbn_osd --msp-udp 14653 --font T/font.png --grid 60x22 --bind 127.0.0.1 --grid 53x20|wbn_rc --osd --bind 10.5.0.1|"
mode mixed /dev/ttyS2
expect "mixed: rc on the UART and --osd" 2 \
	"wbn_osd --msp-udp 14653 --font T/font.png --grid 60x22 --bind 127.0.0.1 --grid 53x20|wbn_rc --uart /dev/ttyS2 --osd --bind 10.5.0.1|"
mode fc /dev/ttyS2
expect "fc: osd on the UART, rc off" 1 "wbn_osd --msp-uart /dev/ttyS2 --font T/font.png --grid 60x22|"
mode fc ""
expect "fc without a UART: nothing" 0 ""
mode mixed ""
expect "mixed without a UART: osd only, rc refuses" 1 "wbn_osd --msp-udp 14653 --font T/font.png --grid 60x22 --bind 127.0.0.1 --grid 53x20|"
mode off ""
expect "off: nothing" 0 ""
mode bogus ""
expect "an unknown MODE: nothing" 0 ""
mode manual ""
sed -i 's|^UART=.*|UART="/dev/ttyS3"|' "$T/etc/wbn_rc.conf"
sed -i 's|^MSP_UDP=.*|MSP_UDP="14653"|' "$T/etc/wbn_osd.conf"
expect "manual: each conf as before the modes" 2 \
	"wbn_osd --msp-udp 14653 --font T/font.png --grid 60x22|wbn_rc --uart /dev/ttyS3 --bind 10.5.0.1|"
mode wbnow ""
expect "a mode overrides the confs' own UART lines" 2 \
	"wbn_osd --msp-udp 14653 --font T/font.png --grid 60x22 --bind 127.0.0.1 --grid 53x20|wbn_rc --osd --bind 10.5.0.1|"
# wbn_venc (D40): in every mode, off included; --fec-auto only when its conf says so.
SVC=S97wbn-venc
mode off ""
expect "wbn_venc in mode off, the shipped FEC=auto: --fec-auto" 1 "wbn_venc --fec-auto|"
sed -i 's|^FEC=.*|FEC="keep"|' "$T/etc/wbn_venc.conf"
expect "wbn_venc, FEC=keep: no option" 1 "wbn_venc |"
sed -i 's|^FEC=.*|FEC="on"|' "$T/etc/wbn_venc.conf"
expect "wbn_venc, FEC=on: refused, not started" 0 ""
sed -i 's|^FEC=.*|FEC="auto"|; s|^ARGS=.*|ARGS="--fec-hold-s 20"|' "$T/etc/wbn_venc.conf"
expect "wbn_venc, FEC=auto: --fec-auto, then ARGS" 1 "wbn_venc --fec-auto --fec-hold-s 20|"
# AUTO_FPS (D46): 50, the shipped value and a conf without the line, adds nothing; 100 its option.
sed -i 's|^AUTO_FPS=.*|AUTO_FPS="100"|' "$T/etc/wbn_venc.conf"
expect "wbn_venc, AUTO_FPS=100: --auto-fps 100" 1 "wbn_venc --fec-auto --auto-fps 100 --fec-hold-s 20|"
sed -i 's|^AUTO_FPS=.*|AUTO_FPS="60"|' "$T/etc/wbn_venc.conf"
expect "wbn_venc, AUTO_FPS=60: refused, not started" 0 ""
sed -i '/^AUTO_FPS=/d' "$T/etc/wbn_venc.conf"
expect "wbn_venc, no AUTO_FPS line (an older conf): as 50" 1 "wbn_venc --fec-auto --fec-hold-s 20|"

# packaging/S96waybeam-now: a camera's now_link gets --auto-floor 2, ahead of ARGS, only while
# wbn_venc.conf says AUTO_FPS="100". The stand-in exits at once; the loop is ended in its 2 s sleep.
printf '#!/bin/sh\necho "now_link $*" >> %s/args\nexit 2\n' "$T" > "$T/bin/now_link"
chmod 755 "$T/bin/now_link"
sed -e "s|=/tmp/|=$T/tmp/|" -e "s|^CONF=.*|CONF=$T/etc/now_link.conf|" -e "s|^VENC_CONF=.*|VENC_CONF=$T/etc/wbn_venc.conf|" \
	-e "s|^DAEMON=.*|DAEMON=$T/bin/now_link|" "$PKG/S96waybeam-now" > "$T/S96waybeam-now"
link() {  # $1: ROLE; the stand-in's arguments
	printf 'ADAPTER="0bda:f72b"\nROLE=%s\nTXPWR_QDB=-8\nARGS="--tun"\n' "$1" > "$T/etc/now_link.conf"
	rm -f "$T/args" "$T"/tmp/*
	sh "$T/S96waybeam-now" start > /dev/null
	i=0
	while [ $i -lt 20 ] && [ ! -s "$T/args" ]; do sleep 0.1; i=$((i + 1)); done
	touch "$T/tmp/now_link.stop"
	kill "$(cat "$T/tmp/now_link.loop.pid")" 2>/dev/null
	head -1 "$T/args" 2>/dev/null
}
expect_link() {
	got=$(link "$2")
	if [ "$got" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: $got"; fail=1; fi
}
expect_link "now_link, no AUTO_FPS line: no floor" 0 "now_link --adapter 0bda:f72b --role 0 --txpwr-qdb -8 --tun"
cp "$PKG/wbn_venc.conf" "$T/etc/"
expect_link "now_link, AUTO_FPS=50 (as shipped): no floor" 0 "now_link --adapter 0bda:f72b --role 0 --txpwr-qdb -8 --tun"
sed -i 's|^AUTO_FPS=.*|AUTO_FPS="100"|' "$T/etc/wbn_venc.conf"
expect_link "now_link, AUTO_FPS=100: --auto-floor 2, ahead of ARGS" 0 "now_link --adapter 0bda:f72b --role 0 --txpwr-qdb -8 --auto-floor 2 --tun"
expect_link "now_link, AUTO_FPS=100 on a ground: no floor" 1 "now_link --adapter 0bda:f72b --role 1 --txpwr-qdb -8 --tun"
rm -f "$T/etc/wbn_venc.conf"
expect_link "now_link, no wbn_venc.conf: no floor" 0 "now_link --adapter 0bda:f72b --role 0 --txpwr-qdb -8 --tun"
exit $fail
