#!/bin/sh
# packaging/wbn-service (S97wbn-rc, S98wbn-osd, S97wbn-venc, S97wbn-set) and S96waybeam-now against a scratch directory
# and stand-in programs that record their arguments: what each camera control
# mode (wbn_mode.conf) starts, and MODE=manual / no file as before the modes.
set -u
PKG=$(cd "$(dirname "$0")/.." && pwd)/packaging
T=$(mktemp -d) || exit 1  # without it the rm below would be in the real /tmp
# S96's restart loop looks for its stop flag in here, after a sleep of up to 2 s: gone before that, it would run on for ever.
cleanup() {
	touch "$T/tmp/now_link.stop"
	lp=$(cat "$T/tmp/now_link.loop.pid" 2>/dev/null)
	i=0
	while [ -n "$lp" ] && kill -0 "$lp" 2>/dev/null && [ $i -lt 50 ]; do sleep 0.1; i=$((i + 1)); done
	rm -rf "$T"
}
trap cleanup EXIT
mkdir -p "$T/etc" "$T/bin" "$T/tmp"
cp "$PKG/wbn_osd.conf" "$PKG/wbn_rc.conf" "$T/etc/"
: > "$T/font.png"
sed -i "s|^FONT=.*|FONT=$T/font.png|; s|^ARGS=.*|ARGS=\"--grid 60x22\"|" "$T/etc/wbn_osd.conf"
sed -i 's|^ARGS=.*|ARGS="--bind 10.5.0.1"|' "$T/etc/wbn_rc.conf"
cp "$PKG/wbn_venc.conf" "$T/etc/"
for n in wbn_rc wbn_osd wbn_venc wbn_set; do printf '#!/bin/sh\necho "%s $*" >> %s/args\nexit 2\n' "$n" "$T" > "$T/bin/$n"; chmod 755 "$T/bin/$n"; done
# (pidof sees the whole machine: a program of that name, such as another build's test, is not this test's)
for s in S97wbn-rc S98wbn-osd S97wbn-venc S97wbn-set; do
	sed -e "s|\([=\"]\)/tmp/|\1$T/tmp/|g" "$PKG/wbn-service" | sed -e "s|^DIR=.*|DIR=$T/etc|" -e "s|^DAEMON=.*|DAEMON=$T/bin/\$NAME|" -e "s/pidof/false/" > "$T/$s"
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
# wbn_set (D51): in every mode, with no conf of its own.
SVC=S97wbn-set
expect "wbn_set: started, no option, no conf" 1 "wbn_set |"
# A death by signal: wbn_osd stays down (its overlay), the others are started again. The scripts' 2 s wait is cut.
printf 'MODE="wbnow"\nUART=""\n' > "$T/etc/wbn_mode.conf"
sed -i 's|^ARGS=.*|ARGS=""|' "$T/etc/wbn_venc.conf"
mkdir "$T/fast"  # the script takes its program from its own name
for s in S97wbn-rc S98wbn-osd S97wbn-venc S97wbn-set; do
	n=$(echo "$s" | sed 's/^S9.wbn-/wbn_/')
	sed 's/sleep 2$/sleep 0.1/' "$T/$s" > "$T/fast/$s"
	printf '#!/bin/sh\necho x >> %s/runs-%s\n[ "$(wc -l < %s/runs-%s)" -lt 3 ] || exit 2\nkill -KILL $$\n' "$T" "$n" "$T" "$n" > "$T/bin/$n"
	rm -f "$T"/tmp/*
	sh "$T/fast/$s" start > /dev/null
	want=3; [ "$n" = wbn_osd ] && want=1
	i=0
	while [ $i -lt 150 ] && ! grep -q "not restarting" "$T/tmp/$n.log" 2>/dev/null; do sleep 0.1; i=$((i + 1)); done
	got=$(wc -l < "$T/runs-$n")
	if [ "$got" -eq $want ]; then echo "ok   $n killed by a signal: $want run(s)"; else echo "FAIL $n killed by a signal: $got runs, want $want"; fail=1; fi
done
# S96waybeam-now: a restart after an exit comes up on the power saved meanwhile, not the one at the start.
sed -e "s|/tmp/|$T/tmp/|g; s|^CONF=.*|CONF=$T/etc/now_link.conf|; s|^DAEMON=.*|DAEMON=$T/bin/now_link|" -e 's|pidof now_link|false|; s|killall now_link|true|; s|modprobe tun|true|' "$PKG/S96waybeam-now" > "$T/S96"
printf 'ADAPTER="0bda:f72b"\nROLE=0\nTXPWR_QDB="-48"\nARGS="--tun"\n' > "$T/etc/now_link.conf"
printf '#!/bin/sh\n[ "$1" = --capabilities ] && { cat %s/caps; exit; }\necho "$*" >> %s/args\nsed -i "s|^TXPWR_QDB=.*|TXPWR_QDB=\\"-10\\"|; s|^ARGS|TXPWR_MAX_QDB=-8\\nARGS|" %s/etc/now_link.conf\n' "$T" "$T" "$T" > "$T/bin/now_link"
echo '{"features":["set","txpwr_auto"]}' > "$T/caps"
chmod 755 "$T/bin/now_link"
rm -f "$T/args"
sh "$T/S96" start > /dev/null
i=0
while [ $i -lt 40 ] && [ "$(cat "$T/args" 2>/dev/null | wc -l)" -lt 2 ]; do sleep 0.1; i=$((i + 1)); done
touch "$T/tmp/now_link.stop"
got=$(head -n 2 "$T/args" | tr '\n' '|')
want="--adapter 0bda:f72b --role 0 --txpwr-qdb -48 --tun|--adapter 0bda:f72b --role 0 --txpwr-qdb -10 --txpwr-max-qdb -8 --tun|"
if [ "$got" = "$want" ]; then echo "ok   now_link restarts on the saved power"; else echo "FAIL now_link restarts on the saved power: got '$got'"; fail=1; fi
# A now_link older than the limit would not start with it, so it does not get it.
while kill -0 "$(cat "$T/tmp/now_link.loop.pid" 2>/dev/null)" 2>/dev/null; do sleep 0.1; done
echo '{"features":["set"]}' > "$T/caps"; rm -f "$T/args"
for q in auto -2; do  # ... and auto, which it would take for 0, or a power over the limit: the limit then
	while kill -0 "$(cat "$T/tmp/now_link.loop.pid" 2>/dev/null)" 2>/dev/null; do sleep 0.1; done
	rm -f "$T/args"; sed -i "s|^TXPWR_QDB=.*|TXPWR_QDB=\"$q\"|" "$T/etc/now_link.conf"
	sh "$T/S96" start > /dev/null
	i=0
	while [ $i -lt 40 ] && [ ! -s "$T/args" ]; do sleep 0.1; i=$((i + 1)); done
	touch "$T/tmp/now_link.stop"
	got=$(head -n 1 "$T/args")
	if [ "$got" = "--adapter 0bda:f72b --role 0 --txpwr-qdb -8 --tun" ]; then echo "ok   an older now_link starts without the limit, and at it ($q)"; else echo "FAIL an older now_link ($q): got '$got'"; fail=1; fi
done
exit $fail
