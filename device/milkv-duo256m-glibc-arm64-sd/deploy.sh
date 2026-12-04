#!/bin/sh
#
# Usage: deploy.sh [-n] HOST [BUNDLE]
#
# Installs an update bundle on a running board over SSH as root and waits
# until the board runs it. BUNDLE defaults to the newest one in out/. -n is
# passed to fwupdate to keep all changes in the overlay.
#

set -eu

usage() {
	echo "Usage: $0 [-n] HOST [BUNDLE]" >&2
	exit 2
}

keep_all=
while getopts n opt; do
	case $opt in
	n) keep_all=1 ;;
	*) usage ;;
	esac
done
shift $((OPTIND - 1))
if [ $# -lt 1 ] || [ $# -gt 2 ]; then
	usage
fi

target=root@$1
if [ $# -eq 2 ]; then
	bundle=$2
else
	# Bundle names start with the build time, so the last match is the newest.
	for bundle in "$(dirname "$0")"/../../out/*.bundle.tar; do :; done
fi
if [ ! -f "$bundle" ]; then
	echo "$0: no bundle found" >&2
	exit 1
fi

remote() {
	ssh -o BatchMode=yes -o ConnectTimeout=5 "$target" "$@"
}

# wait_ssh up|down SECONDS
wait_ssh() {
	i=0
	while [ $i -lt "$2" ]; do
		if remote true 2>/dev/null; then
			[ "$1" = up ] && return 0
		else
			[ "$1" = down ] && return 0
		fi
		sleep 5
		i=$((i + 5))
	done
	echo "$target did not go $1 within $2 seconds" >&2
	exit 1
}

version=$(tar -xOf "$bundle" manifest | sed -n 's/^version=//p')
echo "Uploading $bundle ($version)"
remote 'mkdir -p /data/update && cat > /data/update/bundle.tar.part && mv /data/update/bundle.tar.part /data/update/bundle.tar' <"$bundle"

# fwupdate reboots the board, which may cut the connection (status 255).
status=0
remote fwupdate ${keep_all:+-n} /data/update/bundle.tar || status=$?
if [ $status -ne 0 ] && [ $status -ne 255 ]; then
	exit $status
fi

wait_ssh down 120
echo "Waiting for $target to come back"
wait_ssh up 600

result=$(remote cat /data/update/status)
running=$(remote cat /etc/fw-version)
echo "Update status: $result"
echo "Running: $running"
[ "$result" = "ok $version" ] && [ "$running" = "$version" ]
