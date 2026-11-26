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
for n in wbn_rc wbn_osd; do printf '#!/bin/sh\necho "%s $*" >> %s/args\nexit 2\n' "$n" "$T" > "$T/bin/$n"; chmod 755 "$T/bin/$n"; done
for s in S97wbn-rc S98wbn-osd; do
	sed -e "s|\([=\"]\)/tmp/|\1$T/tmp/|g" "$PKG/wbn-service" | sed -e "s|^DIR=.*|DIR=$T/etc|" -e "s|^DAEMON=.*|DAEMON=$T/bin/\$NAME|" > "$T/$s"
done
fail=0
# Start both; the recorded arguments, sorted, with $T as T.
run() {
	rm -f "$T/args" "$T"/tmp/*
	for s in S97wbn-rc S98wbn-osd; do sh "$T/$s" start > /dev/null; done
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
cp "$PKG/wbn_venc.conf" "$T/etc/"
printf '#!/bin/sh\necho "wbn_venc $*" >> %s/args\nexit 2\n' "$T" > "$T/bin/wbn_venc"; chmod 755 "$T/bin/wbn_venc"
sed -e "s|\([=\"]\)/tmp/|\1$T/tmp/|g" "$PKG/wbn-service" | sed -e "s|^DIR=.*|DIR=$T/etc|" -e "s|^DAEMON=.*|DAEMON=$T/bin/\$NAME|" > "$T/S97wbn-venc"
venc() {
	rm -f "$T/args" "$T"/tmp/*
	sh "$T/S97wbn-venc" start > /dev/null
	i=0
	while [ $i -lt 20 ] && [ ! -s "$T/args" ]; do sleep 0.1; i=$((i + 1)); done
	got=$(tr '\n' '|' < "$T/args" 2>/dev/null)
	if [ "$got" = "$2" ]; then echo "ok   $1"; else echo "FAIL $1: $got"; fail=1; fi
}
mode off ""
venc "wbn_venc in mode off, FEC=keep: no option" "wbn_venc |"
sed -i 's|^FEC=.*|FEC="auto"|; s|^ARGS=.*|ARGS="--fec-hold-s 20"|' "$T/etc/wbn_venc.conf"
venc "wbn_venc, FEC=auto: --fec-auto, then ARGS" "wbn_venc --fec-auto --fec-hold-s 20|"
exit $fail
