#!/bin/sh
set -eu

bb=/bin/busybox
trap 'echo HG1_RAM_USERSPACE_FAILED; exec /bin/busybox sh -i' EXIT
for id in 0 1 2 3 4 5 6; do
    read -r flags < "/sys/class/mtd/mtd$id/flags"
    [ "$((flags & 0x400))" -eq 0 ]
done
read -r expected < /ram-rootfs-digest
actual=$("$bb" sha256sum /dev/mtd5)
[ "${actual%% *}" = "$expected" ]

"$bb" mkdir -p /rom /saved /overlay /newroot
"$bb" mount -t squashfs -o ro /dev/mtdblock5 /rom
"$bb" mount -t jffs2 -o ro /dev/mtdblock6 /saved
"$bb" mount -t tmpfs -o size=4m hg1-overlay /overlay
"$bb" mkdir -p /overlay/upper /overlay/work
while read -r digest name; do
    source="/saved/upper/$name"
    [ -f "$source" ]
    [ ! -L "$source" ]
    value=$("$bb" sha256sum "$source")
    [ "${value%% *}" = "$digest" ]
    "$bb" mkdir -p "/overlay/upper/${name%/*}"
    "$bb" cp -p "$source" "/overlay/upper/$name"
done < /ram-saved-file-digests
"$bb" umount /saved

"$bb" mount -t overlay overlay -o lowerdir=/rom,upperdir=/overlay/upper,workdir=/overlay/work /newroot
[ "$("$bb" chroot /newroot /sbin/uci -q get gpon.optical.enabled)" = 0 ]
"$bb" mkdir -p /newroot/tmp/.uci /newroot/tmp/run /newroot/tmp/lock /newroot/rom /newroot/overlay
for part in rom overlay proc sys dev; do
    "$bb" mount -o move "/$part" "/newroot/$part"
done
export INITRAMFS=1
echo HG1_RAM_USERSPACE_VERIFIED
trap - EXIT
exec "$bb" switch_root /newroot /sbin/init
