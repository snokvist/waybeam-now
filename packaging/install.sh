#!/bin/sh
# Installs (or with --remove, removes) the now_link bundle this script came
# in (docs/DISTRIBUTION.md §5). Unpack it in /tmp and run it from there:
#   tar xf waybeam-now-<ver>-<platform>.tar -C /tmp && sh /tmp/waybeam-now-*/install.sh
# Re-runnable: a file whose sha256 already matches is left alone. The
# operator's config is never overwritten, and --remove keeps it.
# ROOT=<dir> installs under that directory instead and leaves the service
# alone (a test on the host).

set -u
HERE=$(cd "$(dirname "$0")" && pwd)
MANIFEST="$HERE/MANIFEST"
ROOT=${ROOT:-}
INIT=$ROOT/etc/init.d/S96waybeam-now
CONF=/etc/waybeam-now/now_link.conf
MARGIN_KB=256

die() { echo "install: $*" >&2; exit 1; }
[ -f "$MANIFEST" ] || die "no MANIFEST next to install.sh"

# MANIFEST: "VERSION=..." and "PLATFORMS=..." lines, then "<sha256> <size> <path>".
VERSION=$(sed -n 's/^VERSION=//p' "$MANIFEST")
PLATFORMS=$(sed -n 's/^PLATFORMS=//p' "$MANIFEST")
files() { grep -E '^[0-9a-f]{64} [0-9]+ /' "$MANIFEST"; }
sha_ok() { [ "$(sha256sum < "$2" | cut -d' ' -f1)" = "$1" ]; }

[ "$(uname -m)" = armv7l ] || die "not an armv7l camera ($(uname -m))"
PLATFORM=$(sed -n 's/^BUILD_PLATFORM=//p' "$ROOT/etc/os-release" 2>/dev/null)
case " $PLATFORMS " in
	*" $PLATFORM "*) ;;
	*) die "BUILD_PLATFORM '$PLATFORM' is not one of: $PLATFORMS" ;;
esac

stop_service() { [ -z "$ROOT" ] && [ -x "$INIT" ] && "$INIT" stop; }

if [ "${1:-}" = --remove ]; then
	stop_service
	files | while read -r _ _ path; do
		[ "$path" = "$CONF" ] && { echo "keep $path"; continue; }
		rm -f "$ROOT$path" && echo "removed $path"
	done
	exit 0
fi

# Every file in the bundle is checked before anything on the camera changes.
files | while read -r sum _ path; do
	sha_ok "$sum" "$HERE/files$path" || die "sha256 mismatch: $path"
done || exit 1

# Space: what the new files add over the ones they replace, plus a margin.
# A full overlay once left truncated binaries on a camera.
need_kb=$(files | while read -r _ size path; do
	old=0
	[ -f "$ROOT$path" ] && old=$(wc -c < "$ROOT$path")
	[ "$path" = "$CONF" ] && [ -f "$ROOT$CONF" ] && size=$old
	echo $(( (size - old) / 1024 + 1 ))
done | awk '{ s += $1 } END { print s + 0 }')
free_kb=$(df -k "$ROOT/overlay" | awk 'NR == 2 { print $4 }')
[ "$free_kb" -ge $((need_kb + MARGIN_KB)) ] ||
	die "/overlay has ${free_kb} KB free, needs ${need_kb} KB + ${MARGIN_KB} KB margin"

echo "waybeam-now $VERSION on $PLATFORM"
stop_service
files | while read -r sum _ path; do
	src="$HERE/files$path" dst="$ROOT$path"
	if [ "$path" = "$CONF" ] && [ -f "$dst" ]; then
		echo "keep $path (operator config)"
		continue
	fi
	if [ -f "$dst" ] && sha_ok "$sum" "$dst"; then
		echo "same $path"
		continue
	fi
	mkdir -p "$(dirname "$dst")"
	# Truncating frees the old blocks on jffs2, where rm of a running binary may not.
	[ -f "$dst" ] && : > "$dst"
	cp "$src" "$dst.new" && sha_ok "$sum" "$dst.new" ||
		{ rm -f "$dst.new"; die "copy failed: $path"; }
	chmod "$(stat -c %a "$src")" "$dst.new"
	mv "$dst.new" "$dst" && echo "installed $path"
done || exit 1

[ -n "$ROOT" ] && exit 0
# The service refuses to start while the config names no adapter.
"$INIT" start || echo "installed; set ADAPTER in $CONF, then run $INIT start"
