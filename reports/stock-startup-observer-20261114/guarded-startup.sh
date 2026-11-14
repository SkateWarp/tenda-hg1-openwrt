#!/bin/sh
# Run from the reviewed original kernel's serial shell with proc/sys mounted.
set -u

fail()
{
    echo "HG1START_ABORT $*"
    exit 1
}

PATH=/bin:/sbin:/etc/scripts
export PATH

check_flash()
{
    i=0
    while [ "$i" -lt 14 ]; do
        flags=$(cat "/sys/class/mtd/mtd$i/flags") || return 1
        [ "$flags" = 0x800 ] || return 1
        i=$((i + 1))
    done
    [ ! -e /sys/class/mtd/mtd14 ]
}

[ "$#" = 1 ] || fail "missing read-only partition manifest"
case "$1" in
    /var/*.md5) ;;
    *) fail "manifest must be in RAM" ;;
esac
[ -r "$1" ] || fail "partition manifest not found"
check_flash || fail "unexpected MTD write flags"
grep -q '^/dev/root / squashfs ro,' /proc/mounts || fail "unexpected root mount"
[ "$(awk '/^processor[[:space:]]*:/ {n++} END {print n+0}' /proc/cpuinfo)" = 1 ] ||
    fail "unexpected processor count"
[ "$(cat /proc/sys/kernel/panic)" = 0 ] || fail "automatic panic restart enabled"
[ -f /var/hg1_start_watch.ko ] && [ -f /var/hg1_start_report.ko ] || fail "missing checked modules"
[ ! -e /var/hg1-startup.ready ] || fail "startup already prepared"
md5sum /dev/mtd0 /dev/mtd1 /dev/mtd2 /dev/mtd3 >/var/hg1-flash-before.md5 &&
    cmp -s "$1" /var/hg1-flash-before.md5 || fail "protected partition digest mismatch"

mkdir -p /var/factory /var/config /var/tmp /var/log /var/run /var/lock /var/ppp /var/udhcpd /var/udhcpc /var/mnt /var/ct/tmp || fail "RAM directories"
mount -t jffs2 -o ro /dev/mtdblock3 /var/factory || fail "factory read-only mount"
cp -a /var/factory/. /var/config/ || fail "same-unit configuration copy"
umount /var/factory || fail "factory unmount"
grep -q ' /var tmpfs rw,' /proc/mounts || fail "configuration is not on RAM"
grep -q ' /var/factory ' /proc/mounts && fail "factory partition still mounted"
grep -q ' /var/config ' /proc/mounts && fail "configuration unexpectedly overmounted"
mkdir /var/calibration || fail "calibration directory"
mount -t tmpfs -o size=32k tmpfs /var/calibration || fail "calibration RAM mount"
for name in europa.data rtl8290b.data; do
    file="/var/config/$name"
    [ -s "$file" ] && [ ! -L "$file" ] || fail "missing original calibration $name"
    cp -p "$file" "/var/calibration/$name" || fail "calibration snapshot"
done
mount -o remount,ro /var/calibration || fail "read-only calibration volume"
grep -q ' /var/calibration tmpfs ro,' /proc/mounts || fail "calibration volume is writable"
for name in europa.data rtl8290b.data; do
    file="/var/config/$name"
    mount -o bind "/var/calibration/$name" "$file" || fail "calibration bind mount"
    grep -q " $file " /proc/mounts || fail "missing calibration bind"
done
[ ! -e /var/config/ont_factory_finalize ] || fail "pending factory finalization marker"
echo 1 > /tmp/running_startup
/bin/ifconfig lo 127.0.0.1 up || fail "loopback"
/bin/ifconfig nas0 up || echo "HG1START_NOTICE nas0 setup returned an error"
check_flash || fail "flash check before arming"

/bin/insmod /var/hg1_start_watch.ko || fail "recorder rejected kernel or thread creation failed"
: > /var/hg1-startup.ready
echo "HG1START_RECORDER_LOADED"
