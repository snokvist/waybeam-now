#!/bin/sh
# packaging/mkbundle.sh and install.sh (ROOT=, no services) on stand-in
# binaries: each platform's wbn_venc.conf FEC and the Maruko's --no-stbc, the OSD font shipped and never
# replaced, and a first install filling ADAPTER only from exactly one radio.
set -u
HERE=$(cd "$(dirname "$0")/.." && pwd)
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
fail=0
check() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got '$2', want '$3'"; fail=1; fi; }
same() { cmp -s "$1" "$HERE/packaging/osd/font_btfl_hd.png" && echo same; }

mkdir -p "$T/bin"
for b in now_link wbn_osd wbn_venc wbn_set; do printf 'stand-in %s\n' "$b" > "$T/bin/$b"; done
for p in ssc338q_lean hi3516cv6xx_lean ssc378qe_lean; do
	# The host builds bundles (GNU tar): /bin/sh even when busybox runs this.
	/bin/sh "$HERE/packaging/mkbundle.sh" "$T/bin" "$T/out-$p" "$p" > /dev/null || { echo "FAIL mkbundle $p"; exit 1; }
	mkdir -p "$T/x-$p" && tar xf "$T/out-$p"/*.tar -C "$T/x-$p"
done
fec() { sed -n 's/^FEC=//p' "$T"/x-"$1"/*/files/etc/waybeam-now/wbn_venc.conf; }
check "ssc338q bundle: FEC keep" "$(fec ssc338q_lean)" '"keep"'
check "cv610 bundle: FEC auto" "$(fec hi3516cv6xx_lean)" '"auto"'
check "maruko bundle: FEC keep" "$(fec ssc378qe_lean)" '"keep"'
nostbc() { grep -c '^ARGS=".* --no-stbc"$' "$T"/x-"$1"/*/files/etc/waybeam-now/now_link.conf; }
check "maruko bundle: now_link --no-stbc" "$(nostbc ssc378qe_lean)" 1
check "ssc338q bundle: STBC on" "$(nostbc ssc338q_lean)" 0
B=$(echo "$T"/x-hi3516cv6xx_lean/*)
check "the bundle has wbn_set and its service" "$([ -x "$B/files/usr/bin/wbn_set" ] && [ -x "$B/files/etc/init.d/S97wbn-set" ] && echo yes)" yes
check "the bundle ships the OSD font" "$(same "$B/files/usr/share/osd/font_btfl_hd.png")" same

# A camera root: os-release, an overlay to measure, and USB devices VID:PID...
camera() {
	R=$T/root-$1 && shift
	mkdir -p "$R/etc" "$R/overlay"
	echo "BUILD_PLATFORM=hi3516cv6xx_lean" > "$R/etc/os-release"
	n=0 && for vp in "$@"; do usb "$vp"; done
}
# ... one USB device more (and an interface directory, which has no IDs).
usb() {
	n=$((n + 1)) && d=$R/sys/bus/usb/devices/1-$n
	mkdir -p "$d" "$d:1.0" && echo "${1%:*}" > "$d/idVendor" && echo "${1#*:}" > "$d/idProduct"
}
install_on() { ROOT=$R sh "$B/install.sh" > "$R.log" 2>&1 || { echo "FAIL install on $R"; cat "$R.log"; fail=1; }; }
adapter() { sed -n 's/^ADAPTER=//p' "$R/etc/waybeam-now/now_link.conf"; }

camera one 1d6b:0002 0bda:f72b
install_on
check "one radio (and a hub): ADAPTER filled" "$(adapter)" '"0bda:f72b"'
check "a new camera: its low power is said" "$(grep -c '^TX power: -12 dB from .*low: short range' "$R.log")" 1
check "a new camera: its key is the published one" "$(grep -c '^Link key: THE PUBLISHED ONE' "$R.log")" 1
check "the font installed" "$(same "$R/usr/share/osd/font_btfl_hd.png")" same
echo mine > "$R/usr/share/osd/font_btfl_hd.png"
echo 00112233445566778899aabbccddeeff > "$R/etc/waybeam-now/psk"
sed -i 's/^TXPWR_QDB=.*/TXPWR_QDB="auto"/; s/^TXPWR_MAX_QDB=.*/TXPWR_MAX_QDB="-8"/' "$R/etc/waybeam-now/now_link.conf"
for q in -08 - --48 "-48 dB" "" 0; do  # a hand's: never the end of the install
	sed -i "s/^TXPWR_QDB=.*/TXPWR_QDB=\"$q\"/" "$R/etc/waybeam-now/now_link.conf"
	install_on
	check "TXPWR_QDB=\"$q\": the install ends as it should" "$(grep -c '^TX power: ' "$R.log") $(tail -n 1 "$R.log" | cut -c1-8)" "1 Both are"
done
sed -i 's/^TXPWR_QDB=.*/TXPWR_QDB="auto"/' "$R/etc/waybeam-now/now_link.conf"
usb 0bda:a81a
install_on
check "its own key and automatic power" "$(grep -c -e '^Link key: your own' -e '^TX power: automatic, limit -8 quarter dB' "$R.log")" 2
check "a set ADAPTER is never touched" "$(adapter)" '"0bda:f72b"'
check "an operator's font is never replaced" "$(cat "$R/usr/share/osd/font_btfl_hd.png")" mine

camera kept 0bda:f72b
mkdir -p "$R/etc/waybeam-now" && printf 'ADAPTER=""\n' > "$R/etc/waybeam-now/now_link.conf"
install_on
check "an existing empty ADAPTER is the operator's: left alone" "$(adapter)" '""'

camera none 1d6b:0002
install_on
check "no radio: ADAPTER stays empty" "$(adapter)" '""'
check "no radio: says so" "$(grep -c 'set ADAPTER by hand' "$R.log")" 1

camera au 1d6b:0002 0bda:8812
install_on
check "an RTL8812AU (the Maruko camera): ADAPTER filled" "$(adapter)" '"0bda:8812"'

camera two 0bda:f72b 0bda:a81a
install_on
check "two radios: ADAPTER stays empty" "$(adapter)" '""'

exit $fail
