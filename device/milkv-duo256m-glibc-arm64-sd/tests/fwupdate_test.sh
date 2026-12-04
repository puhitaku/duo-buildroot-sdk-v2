#!/bin/sh
#
# Usage: fwupdate_test.sh [BUSYBOX]
#
# Tests the bundle and recovery functions. Needs root for chown and GNU tar
# for mkbundle.sh, e.g.:
#
#   docker run --rm -v "$PWD":/src -w /src alpine sh -c \
#     'apk add -q tar && device/milkv-duo256m-glibc-arm64-sd/tests/fwupdate_test.sh'
#
# With BUSYBOX, the functions run on its applets only, like the recovery
# initramfs does with ramdisk/initramfs/glibc_arm64/bin/busybox.
#

set -eu

BOARD_DIR=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

failures=0

check() {
	description=$1
	shift
	if "$@"; then
		echo "ok - $description"
	else
		echo "not ok - $description"
		failures=$((failures + 1))
	fi
}

not() {
	! "$@"
}

head -c 3000000 /dev/urandom >"$work/rootfs.img"
head -c 100000 /dev/urandom >"$work/boot.img"
"$BOARD_DIR/mkbundle.sh" "$work/bundle.tar" board-x v1 "$work/rootfs.img" "$work/boot.img"
cp "$work/bundle.tar" "$work/broken.tar"
printf 'X' | dd of="$work/broken.tar" bs=1 seek=1000000 conv=notrunc 2>/dev/null

if [ $# -eq 1 ]; then
	mkdir "$work/bin"
	for applet in $("$1" --list); do
		ln -s "$1" "$work/bin/$applet"
	done
	PATH=$work/bin
fi

# shellcheck source=SCRIPTDIR/../overlay/usr/lib/fwupdate/bundle.sh
. "$BOARD_DIR/overlay/usr/lib/fwupdate/bundle.sh"
# shellcheck source=SCRIPTDIR/../recovery/recovery.sh
. "$BOARD_DIR/recovery/recovery.sh"

drop_caches() {
	sync
}

check "bundle_get reads the manifest" [ "$(bundle_get "$work/bundle.tar" version)" = v1 ]
check "bundle_size reads the size of an image" [ "$(bundle_size "$work/bundle.tar" rootfs.squashfs)" = 3000000 ]
check "bundle_verify accepts a bundle from mkbundle.sh" bundle_verify "$work/bundle.tar"
check "bundle_verify rejects a corrupted image" not bundle_verify "$work/broken.tar"
check "bundle_verify rejects a missing bundle" not bundle_verify "$work/missing.tar"

BUNDLE=$work/bundle.tar
ROOT_DEV=$work/root.dev
BOOT_DIR=$work/boot
head -c 5000000 /dev/urandom >"$ROOT_DEV"
mkdir "$BOOT_DIR"
echo old >"$BOOT_DIR/boot.sd"

check "write_rootfs writes and reads back the image" write_rootfs
check "the device starts with the image" [ "$(head -c 3000000 "$ROOT_DEV" | sha256sum)" = "$(sha256sum <"$work/rootfs.img")" ]
check "write_boot writes and reads back boot.sd" write_boot
check "boot.sd is replaced" cmp -s "$work/boot.img" "$BOOT_DIR/boot.sd"
check "no temporary boot.sd is left" [ ! -e "$BOOT_DIR/boot.sd.new" ]

OVERLAY_DIR=$work/overlay
KEEP_LIST=$work/keep.list
upper=$OVERLAY_DIR/upper
mkdir -p "$upper/etc/dropbear" "$upper/home/user/.ssh" "$upper/homework" "$upper/var/lib" "$OVERLAY_DIR/work/work"
echo key >"$upper/etc/dropbear/dropbear_ed25519_host_key"
echo milkv2 >"$upper/etc/hostname"
echo key >"$upper/home/user/.ssh/authorized_keys"
chown 1000:1000 "$upper/home/user"
echo x >"$upper/homework/file"
echo lease >"$upper/var/lib/lease"
printf '/etc/dropbear\n/home/\n' >"$KEEP_LIST"

check "reset_overlay succeeds" reset_overlay
check "a kept file stays" [ -f "$upper/etc/dropbear/dropbear_ed25519_host_key" ]
check "files under a kept directory stay" [ -f "$upper/home/user/.ssh/authorized_keys" ]
check "directories under a kept one keep their owner" [ "$(stat -c %u "$upper/home/user")" = 1000 ]
check "parents of kept paths stay" [ -d "$upper/etc" ]
check "other files go" [ ! -e "$upper/etc/hostname" ]
check "names that only start with a kept path go" [ ! -e "$upper/homework" ]
check "directories without kept paths go" [ ! -e "$upper/var" ]
check "the work directory goes" [ ! -e "$OVERLAY_DIR/work" ]

rm -f "$KEEP_LIST"
mkdir -p "$upper/var/lib" "$OVERLAY_DIR/work/work"
echo lease >"$upper/var/lib/lease"

check "reset_overlay succeeds without a keep list" reset_overlay
check "without a keep list, every change stays" [ -f "$upper/var/lib/lease" ]
check "without a keep list, the work directory stays" [ -d "$OVERLAY_DIR/work/work" ]

[ "$failures" -eq 0 ]
