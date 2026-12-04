# Steps of the recovery initramfs, kept out of init so that tests can run
# them. They read BUNDLE, ROOT_DEV, BOOT_DIR, KEEP_LIST and OVERLAY_DIR.

drop_caches() {
	sync
	echo 3 >/proc/sys/vm/drop_caches
}

# Writes rootfs.squashfs to ROOT_DEV and checks what the card reads back.
write_rootfs() {
	tar -xOf "$BUNDLE" rootfs.squashfs | dd of="$ROOT_DEV" bs=1M conv=fsync 2>/dev/null || return 1
	drop_caches
	[ "$(head -c "$(bundle_size "$BUNDLE" rootfs.squashfs)" "$ROOT_DEV" | sha256sum | cut -d' ' -f1)" = \
		"$(bundle_sum "$BUNDLE" rootfs.squashfs)" ]
}

write_boot() {
	tar -xOf "$BUNDLE" boot.sd >"$BOOT_DIR/boot.sd.new" || return 1
	drop_caches
	[ "$(sha256sum <"$BOOT_DIR/boot.sd.new" | cut -d' ' -f1)" = "$(bundle_sum "$BUNDLE" boot.sd)" ] || return 1
	mv "$BOOT_DIR/boot.sd.new" "$BOOT_DIR/boot.sd"
}

# is_kept PATH: PATH, relative to the root, is in KEEP_LIST, under a path in
# it or a parent of one.
is_kept() {
	while read -r keep; do
		keep=${keep#/}
		keep=${keep%/}
		case $1 in
		"$keep" | "$keep"/*) return 0 ;;
		esac
		case $keep in
		"$1"/*) return 0 ;;
		esac
	done <"$KEEP_LIST"
	return 1
}

# Drops the overlay changes outside KEEP_LIST, or none without KEEP_LIST
# (fwupdate -n). Removing in place rather than copying the kept paths to a
# fresh upper directory preserves the owners and modes of their parent
# directories.
reset_overlay() {
	[ -f "$KEEP_LIST" ] || return 0
	rm -rf "$OVERLAY_DIR/work"
	[ -d "$OVERLAY_DIR/upper" ] || return 0
	(
		cd "$OVERLAY_DIR/upper" || exit 1
		find . -mindepth 1 -depth | while read -r path; do
			is_kept "${path#./}" || rm -rf "$path"
		done
	)
}
