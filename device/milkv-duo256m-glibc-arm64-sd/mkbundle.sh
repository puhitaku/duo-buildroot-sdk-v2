#!/bin/sh
#
# Usage: mkbundle.sh OUTPUT BOARD VERSION ROOTFS BOOT
#
# Creates the update bundle that fwupdate installs. See
# overlay/usr/lib/fwupdate/bundle.sh for the format.
#

set -eu

if [ $# -ne 5 ]; then
	echo "Usage: $0 OUTPUT BOARD VERSION ROOTFS BOOT" >&2
	exit 2
fi

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

cp "$4" "$tmp/rootfs.squashfs"
cp "$5" "$tmp/boot.sd"
printf 'format=1\nboard=%s\nversion=%s\n' "$2" "$3" >"$tmp/manifest"
(cd "$tmp" && sha256sum rootfs.squashfs boot.sd >sha256sums)
tar -C "$tmp" --owner=0 --group=0 --numeric-owner -cf "$1" \
	manifest sha256sums rootfs.squashfs boot.sd
