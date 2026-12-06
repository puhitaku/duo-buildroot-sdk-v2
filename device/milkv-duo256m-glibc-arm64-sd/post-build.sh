#!/bin/sh
#
# Buildroot post-build script. permissions.txt sets the owners and modes of
# the files installed here.
#

set -eu

TARGET_DIR=$1
BOARD_DIR=$(dirname "$0")

# authorized_keys is ignored by git, so images built by CI get no keys.
keys=$BOARD_DIR/authorized_keys
[ -f "$keys" ] || keys=/dev/null
for home in root home/user; do
	install -D -m 0600 "$keys" "$TARGET_DIR/$home/.ssh/authorized_keys"
done

# The device tree gives the LED the heartbeat trigger, which S99user would
# fight over by running blink.sh.
rm -f "$TARGET_DIR/mnt/system/blink.sh"

# cvi_mpi always installs uvcenc, which only go2rtc runs.
[ "${FLAVOR:-}" = camera ] || rm -f "$TARGET_DIR/mnt/system/usr/bin/uvcenc"

commit=$(git -c safe.directory='*' -C "$BOARD_DIR" describe --always --dirty 2>/dev/null || echo unknown)
echo "$(date -u +%Y%m%dT%H%M%SZ)-$commit${FLAVOR:+-$FLAVOR}" >"$TARGET_DIR/etc/fw-version"
