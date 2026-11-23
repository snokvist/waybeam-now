#!/bin/sh
# Builds the install bundle (docs/DISTRIBUTION.md §5):
#   packaging/mkbundle.sh <bin dir> <out dir> <BUILD_PLATFORM>...
# <bin dir> holds the stripped now_link, and wbn_rc and wbn_osd when the
# bundle carries them (each with its init script and conf). It writes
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
install -D -m 0600 "$PKG/psk" "$ROOT/files/etc/waybeam-now/psk"
for p in rc:S97 osd:S98; do
	n=wbn_${p%%:*}
	[ -f "$BIN/$n" ] || continue
	install -D -m 0755 "$BIN/$n" "$ROOT/files/usr/bin/$n"
	install -D -m 0755 "$PKG/wbn-service" "$ROOT/files/etc/init.d/${p#*:}wbn-${p%%:*}"
	install -D -m 0644 "$PKG/$n.conf" "$ROOT/files/etc/waybeam-now/$n.conf"
done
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
