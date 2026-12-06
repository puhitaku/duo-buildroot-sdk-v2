# Milk-V Duo series buildroot SDK V2

```
./build.sh lunch
```

For more detailed documentation, please refer to: [https://milkv.io/docs/duo/getting-started/buildroot-sdk](https://milkv.io/docs/duo/getting-started/buildroot-sdk)

## Flightradar24 feeder (Milk-V Duo 256M, Cortex-A53)

`milkv-duo256m-glibc-arm64-sd` is an SD image for an RTL-SDR + dump1090 + fr24feed feeder.
Its camera flavor also streams a USB webcam.
It runs on the ARM core, so connect pin 35 (Boot-Switch) to GND; otherwise the boot ROM resets in a loop.

### Build

To log in with SSH keys, put them in `device/milkv-duo256m-glibc-arm64-sd/authorized_keys` first.
The file is ignored by git, so images built by CI have no keys.

```
cp ~/.ssh/id_ed25519.pub device/milkv-duo256m-glibc-arm64-sd/authorized_keys
./build.sh milkv-duo256m-glibc-arm64-sd
FLAVOR=camera ./build.sh milkv-duo256m-glibc-arm64-sd
```

`out/` gets the SD image (`*.img`) and an update bundle (`*.bundle.tar`), named `*-camera_*` for the camera flavor.
Buildroot cannot remove packages, so delete `buildroot/output/milkv-duo256m-glibc-arm64-sd` before switching from the camera flavor to the plain image.
Pushing a `v*` tag builds both flavors on GitHub Actions and publishes them as a release.

After a full build, changes to the rootfs rebuild in minutes, with `FLAVOR` set as in the full build:

```
source build/envsetup_milkv.sh milkv-duo256m-glibc-arm64-sd
pack_rootfs && pack_sd_image
```

The bundle is then `install/soc_sg2002_milkv_duo256m_glibc_arm64_sd/milkv-duo256m-glibc-arm64-sd.bundle.tar`.

On Apple Silicon, build in an amd64 container with Rosetta (Colima: `--vm-type vz --vz-rosetta`).
Install GNU make 4.4 or later in the container: with 4.3, sub-makes fail with "write jobserver: Bad file descriptor" under Rosetta.

### System

- Hostname `milkv`, reachable as `milkv.local` (Avahi). Ethernet uses DHCP.
- The MAC address is derived from the chip's unique ID, so it stays the same.
- SSH as `root` or `user`, with the keys built in or a password: `user` / `password`, `root` / `milkv`.
- vim, tmux and htop are installed.
- The LED shows a heartbeat, and the hardware watchdog resets the board when it hangs.
- The USB port stays in host mode for the RTL-SDR.

### Feeding

dump1090 starts at boot; its options are in `/etc/default/dump1090`.
fr24feed starts once it has a sharing key. Get one by running this once on the board:

```
fr24feed-signup
```

It runs the fr24feed sign-up wizard, then points fr24feed at dump1090 whatever receiver you pick.
After that, the board feeds whenever it is powered on.
Its status page is at http://milkv.local:8754/, and both log to `/var/log/messages`.

### Camera

In the camera flavor, go2rtc streams a USB webcam as H.264 at `rtsp://user:password@milkv.local:8554/cam`.
While someone watches, it runs `uvcenc`, which encodes the camera's MJPEG with the SoC's video codecs.

- The stream is set in `/etc/go2rtc.yaml`: 1920x1080 at a constant 15 fps, VBR up to 4 Mbps.
- Change the RTSP user name and password there too.
- `/mnt/system/usr/bin/uvcenc -h` lists the options, e.g. `-t rot180` for a camera mounted upside down.
- `/mnt/system/usr/bin/uvcenc -l` lists what the cameras can capture and marks what uvcenc can encode: 4:2:2 MJPEG up to 1920x1080.
- The go2rtc web UI and API listen only on the board, at `127.0.0.1:1984`.

### Storage

| Partition | Content |
|---|---|
| 1 boot (FAT) | `fip.bin`, `boot.sd`, `recovery.sd`, `bootenv.txt` while updating |
| 2 rootfs | squashfs, read-only, also at `/rom` |
| 3 data (ext4) | overlay changes in `/data/overlay`, staged updates in `/data/update` |

`/` is the rootfs with the changes in `/data/overlay/upper` on top.
`touch /data/overlay/reset` and reboot to discard all changes.

### Update

From the build machine:

```
device/milkv-duo256m-glibc-arm64-sd/deploy.sh [-n] milkv.local [BUNDLE]
```

It logs in as root with a key, uploads the bundle (by default the newest in `out/`), runs `fwupdate` on the board and waits until the board runs it.
`fwupdate [-n] BUNDLE` on the board:

1. verifies the bundle and stages it in `/data/update`,
2. writes `boot_mode=update` to `/boot/bootenv.txt` and reboots,
3. U-Boot boots `recovery.sd` instead of `boot.sd`. Its initramfs writes the rootfs and `boot.sd`, reads them back, resets the overlay, removes `bootenv.txt` and reboots.

- Changes under the paths in `/etc/fwupdate.keep` survive, the rest of the overlay is reset. With `-n`, all changes survive.
- A power cut in step 3 retries the update at the next boot.
- The result is in `/data/update/status`.
- `fip.bin` (U-Boot) and `recovery.sd` change only by flashing the SD card.
