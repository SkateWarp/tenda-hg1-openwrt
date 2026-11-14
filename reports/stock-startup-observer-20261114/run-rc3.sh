#!/bin/sh
set -u
PATH=/bin:/sbin:/etc/scripts
export PATH

if [ ! -f /var/hg1-startup.ready ] || [ -e /var/hg1-startup.ran ]; then
    echo "HG1START_ABORT rc3 refused"
    exit 1
fi
: > /var/hg1-startup.ran

echo "HG1START_RC3_BEGIN"
sh /etc/init.d/rc3
echo "HG1START_RC3_RETURN status=$?"
# Retain the rc3 daemons, with the separate post-boot watchdog left inactive.
ps | awk '/omci_app/ && !/awk/ && !/sh -c/ {print "HG1START_OMCI_PROCESS " $1}'
awk '$1 == "europa_drv" || $1 == "omcidrv" {print "HG1START_MODULE " $1}' /proc/modules
echo "HG1START_WAIT_BEGIN"
sleep 120
echo "HG1START_WAIT_END"

# A completed reporter deliberately returns a nonzero module init result.
/bin/insmod /var/hg1_start_report.ko >/var/hg1-startup-report.stderr 2>&1
for name in europa.data rtl8290b.data; do
    if ! cmp -s "/var/config/$name" "/var/calibration/$name"; then
        echo "HG1START_ABORT calibration digest mismatch"
        exit 1
    fi
done
if ! md5sum /dev/mtd0 /dev/mtd1 /dev/mtd2 /dev/mtd3 >/var/hg1-flash-after.md5 ||
    ! cmp -s /var/hg1-flash.md5 /var/hg1-flash-after.md5; then
    echo "HG1START_ABORT protected partition digest mismatch"
    exit 1
fi
echo "HG1START_PHYSICAL_DONE"
