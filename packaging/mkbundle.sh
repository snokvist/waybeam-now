#!/bin/sh
# Builds the install bundle (docs/DISTRIBUTION.md §5):
#   packaging/mkbundle.sh <bin dir> <out dir> <BUILD_PLATFORM>...
# <bin dir> holds the stripped now_link, and wbn_rc, wbn_osd, wbn_venc and wbn_set
# when the bundle carries them (each with its init script and conf). It writes
# <out dir>/waybeam-now-<version>-<first platform>.tar, holding
# install.sh, MANIFEST and files/ at their camera paths. The camera's busybox
# tar has no -z, so the tar is plain.

set -eu
[ $# -ge 3 ] || { echo "usage: $0 <bin dir> <out dir> <BUILD_PLATFORM>..." >&2; exit 2; }
BIN=$1 OUT=$2
[ -f "$BIN/now_link" ] || { echo "$0: no $BIN/now_link" >&2; exit 2; }
shift 2
PKG=$(cd "$(dirname "$0")" && pwd)
VERSION=$(git -C "$PKG" describe --always --dirty)
NAME=waybeam-now-$VERSION-$1
STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT
ROOT=$STAGE/$NAME

install -D -m 0755 "$BIN/now_link" "$ROOT/files/usr/bin/now_link"
install -D -m 0755 "$PKG/S96waybeam-now" "$ROOT/files/etc/init.d/S96waybeam-now"
install -D -m 0644 "$PKG/now_link.conf" "$ROOT/files/etc/waybeam-now/now_link.conf"
# The Maruko's own RTL8812AU, on some boots, airs STBC from its second chain that nothing decodes (D26).
case "$*" in
	*ssc378qe*) sed -i 's/^ARGS="\(.*\)"$/ARGS="\1 --no-stbc"/' "$ROOT/files/etc/waybeam-now/now_link.conf" ;;
esac
install -D -m 0600 "$PKG/psk" "$ROOT/files/etc/waybeam-now/psk"
# wbn_rc and wbn_osd: one init script, installed under the name that picks
# the program.
if [ -f "$BIN/wbn_rc" ]; then
	install -D -m 0755 "$BIN/wbn_rc" "$ROOT/files/usr/bin/wbn_rc"
	install -D -m 0755 "$PKG/wbn-service" "$ROOT/files/etc/init.d/S97wbn-rc"
	install -D -m 0644 "$PKG/wbn_rc.conf" "$ROOT/files/etc/waybeam-now/wbn_rc.conf"
fi
if [ -f "$BIN/wbn_osd" ]; then
	install -D -m 0755 "$BIN/wbn_osd" "$ROOT/files/usr/bin/wbn_osd"
	install -D -m 0755 "$PKG/wbn-service" "$ROOT/files/etc/init.d/S98wbn-osd"
	install -D -m 0644 "$PKG/wbn_osd.conf" "$ROOT/files/etc/waybeam-now/wbn_osd.conf"
	install -D -m 0644 "$PKG/osd/font_btfl_hd.png" "$ROOT/files/usr/share/osd/font_btfl_hd.png"
	install -D -m 0644 "$PKG/osd/NOTICE" "$ROOT/files/usr/share/osd/NOTICE"
fi
if [ -f "$BIN/wbn_venc" ]; then
	install -D -m 0755 "$BIN/wbn_venc" "$ROOT/files/usr/bin/wbn_venc"
	install -D -m 0755 "$PKG/wbn-service" "$ROOT/files/etc/init.d/S97wbn-venc"
	install -D -m 0644 "$PKG/wbn_venc.conf" "$ROOT/files/etc/waybeam-now/wbn_venc.conf"
	# SigmaStar (Star6E, Maruko): an FEC toggle is an IDR there, and auto toggles
	# at every link flap, so venc's own FEC (on in the images) stays as it is.
	case "$*" in
		*ssc33* | *ssc37* | *star6e* | *maruko*) sed -i 's/^FEC="auto"$/FEC="keep"/' "$ROOT/files/etc/waybeam-now/wbn_venc.conf" ;;
	esac
fi
if [ -f "$BIN/wbn_set" ]; then  # no conf
	install -D -m 0755 "$BIN/wbn_set" "$ROOT/files/usr/bin/wbn_set"
	install -D -m 0755 "$PKG/wbn-service" "$ROOT/files/etc/init.d/S97wbn-set"
fi
# The camera control mode both read (MODE=manual: their confs decide).
if [ -f "$BIN/wbn_rc" ] || [ -f "$BIN/wbn_osd" ]; then
	install -D -m 0644 "$PKG/wbn_mode.conf" "$ROOT/files/etc/waybeam-now/wbn_mode.conf"
fi
# The settings page (venc serves it in place of its own) and its endpoint.
install -D -m 0644 "$PKG/www/dashboard.html" "$ROOT/files/usr/share/www/dashboard.html"
install -D -m 0755 "$PKG/www/cgi-bin/settings" "$ROOT/files/usr/share/wbn/www/cgi-bin/settings"
install -D -m 0755 "$PKG/S99wbn-settings" "$ROOT/files/etc/init.d/S99wbn-settings"
install -m 0755 "$PKG/install.sh" "$ROOT/install.sh"
{
	echo "VERSION=$VERSION"
	echo "PLATFORMS=$*"
	(cd "$ROOT/files" && find . -type f | sort | while read -r f; do
		echo "$(sha256sum < "$f" | cut -d' ' -f1) $(wc -c < "$f") ${f#.}"
	done)
} > "$ROOT/MANIFEST"
mkdir -p "$OUT"
tar -C "$STAGE" --owner=0 --group=0 --sort=name \
	--mtime="@$(git -C "$PKG" log -1 --format=%ct)" -cf "$OUT/$NAME.tar" "$NAME"
echo "$OUT/$NAME.tar"
