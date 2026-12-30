#!/bin/sh
# Installs (or with --remove, removes) the bundle this script came in:
# now_link, and wbn_rc / wbn_osd / wbn_venc / wbn_set when it carries them (docs/DISTRIBUTION.md
# §5). Unpack it in /tmp and run it from there:
#   tar xf waybeam-now-<ver>-<platform>.tar -C /tmp && sh /tmp/waybeam-now-*/install.sh
# Re-runnable: a file whose sha256 already matches is left alone. The
# operator's configs, key and OSD font are never overwritten, and --remove
# keeps them.
# ROOT=<dir> installs under that directory instead and leaves the services
# alone (a test on the host).

set -u
HERE=$(cd "$(dirname "$0")" && pwd)
MANIFEST="$HERE/MANIFEST"
ROOT=${ROOT:-}
SERVICES="S96waybeam-now S97wbn-rc S97wbn-venc S97wbn-set S98wbn-osd S99wbn-settings"  # started in this order
# Stopped in reverse: the OSD (overlay teardown) is the likeliest to fail, and
# an install that aborts then has not yet stopped now_link, the link the
# camera may only be reachable through.
STOP_ORDER="S99wbn-settings S98wbn-osd S97wbn-set S97wbn-venc S97wbn-rc S96waybeam-now"
kept() { case $1 in /etc/waybeam-now/*.conf | /etc/waybeam-now/psk | /usr/share/osd/*) ;; *) return 1 ;; esac; }  # installed when missing, never replaced
MARGIN_KB=256

die() { echo "install: $*" >&2; exit 1; }
[ -f "$MANIFEST" ] || die "no MANIFEST next to install.sh"
case "$*" in
	"" | --remove) ;;
	*) die "usage: $0 [--remove]" ;;
esac

# MANIFEST: "VERSION=..." and "PLATFORMS=..." lines, then "<sha256> <size> <path>".
VERSION=$(sed -n 's/^VERSION=//p' "$MANIFEST")
PLATFORMS=$(sed -n 's/^PLATFORMS=//p' "$MANIFEST")
files() { grep -E '^[0-9a-f]{64} [0-9]+ /' "$MANIFEST"; }
sha_ok() { [ "$(sha256sum < "$2" | cut -d' ' -f1)" = "$1" ]; }

[ -n "$ROOT" ] || [ "$(uname -m)" = armv7l ] || die "not an armv7l camera ($(uname -m))"
PLATFORM=$(sed -n 's/^BUILD_PLATFORM=//p' "$ROOT/etc/os-release" 2>/dev/null)
case " $PLATFORMS " in
	*" $PLATFORM "*) ;;
	*) die "BUILD_PLATFORM '$PLATFORM' is not one of: $PLATFORMS" ;;
esac

# Every service is stopped before its files change; one that does not stop
# (they never escalate past SIGTERM) ends the install untouched.
stop_services() {
	[ -n "$ROOT" ] && return 0
	for s in $STOP_ORDER; do
		[ -x "/etc/init.d/$s" ] || continue
		"/etc/init.d/$s" stop || die "/etc/init.d/$s did not stop; no file changed"
	done
}

if [ "${1:-}" = --remove ]; then
	stop_services
	files | while read -r _ _ path; do
		kept "$path" && { echo "keep $path"; continue; }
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
	kept "$path" && [ -f "$ROOT$path" ] && size=$old
	echo $(( (size - old) / 1024 + 1 ))
done | awk '{ s += $1 } END { print s + 0 }')
free_kb() { df -k "$ROOT/overlay" | awk 'NR == 2 { print $4 }'; }
[ "$(free_kb)" -ge $((need_kb + MARGIN_KB)) ] ||
	die "/overlay has $(free_kb) KB free, needs ${need_kb} KB + ${MARGIN_KB} KB margin"

echo "waybeam-now $VERSION on $PLATFORM"
CONF="$ROOT/etc/waybeam-now/now_link.conf"
[ -f "$CONF" ] && first=0 || first=1
stop_services
files | while read -r sum size path; do
	src="$HERE/files$path" dst="$ROOT$path"
	if kept "$path" && [ -f "$dst" ]; then
		echo "keep $path (operator file)"
		continue
	fi
	if [ -f "$dst" ] && sha_ok "$sum" "$dst"; then
		echo "same $path"
		continue
	fi
	mkdir -p "$(dirname "$dst")"
	# The old file stays until the rename, unless there is no room for both:
	# then truncating it frees its blocks on jffs2 (rm of a running binary
	# may not), and a failed copy leaves it empty until a re-run.
	if [ -f "$dst" ] && [ "$(free_kb)" -lt $((size / 1024 + MARGIN_KB)) ]; then
		echo "no room for both copies of $path: replacing in place"
		: > "$dst"
	fi
	cp -p "$src" "$dst.new" && sha_ok "$sum" "$dst.new" ||
		{ rm -f "$dst.new"; die "copy failed: $path"; }
	mv "$dst.new" "$dst" || die "rename failed: $path"
	echo "installed $path"
done || exit 1

# A first install (no now_link.conf before it) fills the empty ADAPTER when the
# camera has exactly one of the radios the conf names: the install is the act
# that configures it. An existing conf, ADAPTER="" included, is the operator's.
if [ "$first" = 1 ] && grep -qx 'ADAPTER=""' "$CONF" 2>/dev/null; then
	radios=$(for d in "$ROOT"/sys/bus/usb/devices/*; do
		[ -f "$d/idVendor" ] && read -r v < "$d/idVendor" && read -r p < "$d/idProduct" && echo "$v:$p"
	done | grep -xE '0bda:(f72b|a81a|8812)')
	# shellcheck disable=SC2086 # one VID:PID a word
	set -- $radios
	case $# in
		1) sed -i "s/^ADAPTER=\"\"\$/ADAPTER=\"$1\"/" "$CONF" && echo "now_link.conf: ADAPTER=\"$1\" (the camera's radio)" ;;
		0) echo "now_link.conf: no known radio found; set ADAPTER by hand" ;;
		*) echo "now_link.conf: more than one radio ($*); set ADAPTER by hand" ;;
	esac
fi

# What a new camera's owner has to know, said where they look: it starts at the
# bench's low power, and with a key that anyone can read in this repo.
# (The conf is read as S96waybeam-now reads it.)
q=$(TXPWR_QDB=; . "$CONF"; echo "$TXPWR_QDB")
case $q in
	auto) m=$(TXPWR_MAX_QDB=; . "$CONF"; echo "$TXPWR_MAX_QDB"); echo "TX power: automatic, limit ${m:-none}${m:+ quarter dB}" ;;
	*)
		# Only a plain number is counted with: a failed $(( )) ends the shell, with the services stopped.
		if echo "${q:-0}" | grep -qxE '0|-?[1-9][0-9]{0,3}'; then
			low=
			[ "${q:-0}" -le -24 ] && low=" (low: short range until you raise it)"
			echo "TX power: $((${q:-0} / 4)) dB from the radio's default$low"
		else
			echo "TX power: check TXPWR_QDB=\"$q\" in now_link.conf"
		fi
		;;
esac
psk=/etc/waybeam-now/psk
if sha_ok "$(files | awk -v p=$psk '$3 == p { print $1 }')" "$ROOT$psk"; then
	echo "Link key: THE PUBLISHED ONE. Anyone who has it can change this camera's settings: set your own"
else
	echo "Link key: your own"
fi
echo "Both are on the camera's settings page: http:// and its IP address"

[ -n "$ROOT" ] && exit 0
# Each service refuses to start while its config is unset (now_link: no
# ADAPTER, when the step above found no single radio; wbn_rc, wbn_osd:
# MODE=manual in wbn_mode.conf and no UART), so a first install starts at most
# now_link and wbn_venc, which leaves venc alone until now_link runs.
for s in $SERVICES; do
	[ -x "/etc/init.d/$s" ] || continue
	"/etc/init.d/$s" start || echo "installed; $s did not start (reason above): /etc/init.d/$s start once it can"
done
