# Reads firmware update bundles: uncompressed tar files that hold a manifest
# of key=value lines, sha256sums and the images listed in it. Shared by
# fwupdate and the recovery initramfs, so it sticks to old busybox applets.

# bundle_get BUNDLE KEY
bundle_get() {
	tar -xOf "$1" manifest | sed -n "s/^$2=//p"
}

# bundle_sum BUNDLE NAME
bundle_sum() {
	tar -xOf "$1" sha256sums | awk -v name="$2" '$2 == name { print $1 }'
}

# bundle_size BUNDLE NAME
bundle_size() {
	tar -tvf "$1" "$2" | awk '{ print $3 }'
}

# bundle_verify BUNDLE: checks the format, the required images and every
# checksum.
bundle_verify() {
	if [ "$(bundle_get "$1" format)" != 1 ]; then
		echo "$1: unknown bundle format" >&2
		return 1
	fi
	for name in rootfs.squashfs boot.sd; do
		if [ -z "$(bundle_sum "$1" "$name")" ]; then
			echo "$1: $name is missing" >&2
			return 1
		fi
	done
	for name in $(tar -xOf "$1" sha256sums | awk '{ print $2 }'); do
		if [ "$(tar -xOf "$1" "$name" | sha256sum | cut -d' ' -f1)" != "$(bundle_sum "$1" "$name")" ]; then
			echo "$1: $name does not match its checksum" >&2
			return 1
		fi
	done
}
