#!/bin/sh
#
# Buildroot post-build script.
#

set -eu

TARGET_DIR=$1
BOARD_DIR=$(dirname "$0")

commit=$(git -c safe.directory='*' -C "$BOARD_DIR" describe --always --dirty 2>/dev/null || echo unknown)
echo "$(date -u +%Y%m%dT%H%M%SZ)-$commit" >"$TARGET_DIR/etc/fw-version"
