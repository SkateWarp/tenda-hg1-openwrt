#!/usr/bin/env python3
"""Exercise JFFS2 whiteout lifetime and the actual procd RAM handoff in Malta."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import time

from qemu_control import ROOT, VM, inputs, record, save, unique

HERE = Path(__file__).resolve().parent
FIXTURE_IMAGE = '/tmp/jffs2-upgrade-fixture'
FIXTURE_FILE = '/etc/jffs2-persistence-fixture'
FIXTURE_VALUE = 'jffs2-persistence-before-handoff'
BUSY_INODE = rb'VFS: Busy inodes after unmount of [^\r\n]+ \(jffs2\)'
FAULTS = (b'Kernel panic', b'Out of memory:', b'oom-kill:', b'Unable to handle kernel')


def ready(vm):
    vm.boot()
    vm.run("for i in $(seq 1 100); do grep -q ' /overlay jffs2 rw,' /proc/mounts "
           "&& pidof rpcd >/dev/null && break; sleep 1; done; "
           'test "$(cat /proc/1/comm)" = procd && '
           "grep -q ' /overlay jffs2 rw,' /proc/mounts && pidof rpcd >/dev/null",
           timeout=120)


def upload(vm, path, contents):
    # Printable octal preserves tabs and newlines through the BusyBox line editor.
    # Each command fits its 512-byte input buffer, including the reply tag.
    vm.run(': > ' + path)
    for offset in range(0, len(contents), 48):
        octal = ''.join('\\%04o' % value for value in contents[offset:offset + 48])
        vm.run("printf '%b' " + shlex.quote(octal) + ' >> ' + path)
    digest = hashlib.sha256(contents).hexdigest()
    vm.run('chmod 700 ' + path + ' && test "$(sha256sum ' + path +
           " | cut -d ' ' -f 1)\" = " + digest)


def probe_binary(directory):
    toolchain = unique((ROOT / 'staging_dir').glob('toolchain-mips_mips32_gcc-*_musl'))
    target = unique((ROOT / 'staging_dir').glob('target-mips_mips32_musl'))
    compiler = toolchain / 'bin/mips-openwrt-linux-musl-gcc'
    binary = directory / 'whiteout-probe'
    source = HERE / 'test_jffs2_whiteout.c'
    command = [str(compiler), '-Os', '-static', '-Wall', '-Wextra', '-Werror',
               '-o', str(binary), str(source)]
    with (directory / 'probe-build.log').open('w') as log:
        subprocess.run(command, env=dict(os.environ, STAGING_DIR=str(target)),
                       stdout=log, stderr=subprocess.STDOUT, check=True)
    save(directory / 'probe-build.json', dict(command=command, source=record(source),
                                             binary=record(binary)))
    data = binary.read_bytes()
    medium = directory / 'probe.disk'
    medium.write_bytes(data + b'\0' * (-len(data) % 4096))
    return medium


def direct(kernel, rootfs, overlay, directory, medium):
    disk = directory / 'jffs2.disk'
    disk.write_bytes(bytes.fromhex('deadc0de') + b'\xff' * (1024 * 1024 - 4))
    extra = ['-drive', 'file=' + str(medium) + ',if=none,format=raw,readonly=on,id=probe',
             '-device', 'virtio-blk-pci,drive=probe',
             '-drive', 'file=' + str(disk) + ',if=none,format=raw,id=testfs',
             '-device', 'virtio-blk-pci,drive=testfs']
    checks = {}
    vm = VM(kernel, rootfs, directory / 'direct', overlay, network=extra)
    try:
        ready(vm)
        vm.run('dd if=/dev/vdc of=/tmp/whiteout-probe bs=4096 && chmod 700 /tmp/whiteout-probe')
        vm.run("printf '%s\\n' /dev/vdd,4096,whiteout-test > "
               '/sys/module/block2mtd/parameters/block2mtd; '
               'for i in $(seq 1 20); do test -b /dev/mtdblock1 && break; sleep 1; done; '
               "grep -q 'whiteout-test' /proc/mtd && test -b /dev/mtdblock1", timeout=30)
        vm.run('mkdir /tmp/whiteout-fs && mount -t jffs2 /dev/mtdblock1 /tmp/whiteout-fs')
        vm.run("printf '%s\\n' " + FIXTURE_VALUE + ' > /tmp/whiteout-fs/sentinel')
        output = vm.run('/tmp/whiteout-probe /tmp/whiteout-fs')
        checks['64_whiteout_creations_and_removals'] = bool(
            re.search(r'\nJFFS2_WHITEOUT_ITERATIONS=64\r?\n', output))
        checks['ordinary_mknod'] = bool(re.search(r'\nJFFS2_ORDINARY_NODE_PASS\r?\n', output))
        output = vm.run('sync; if mount -o remount,ro /tmp/whiteout-fs; '
                        'then echo JFFS2_READONLY_PASS; else echo JFFS2_READONLY_FAIL; fi')
        checks['read_only_remount'] = bool(re.search(r'\nJFFS2_READONLY_PASS\r?\n', output))
        vm.run('umount /tmp/whiteout-fs && sleep 1 && '
               '! grep -q " /tmp/whiteout-fs " /proc/mounts')
        checks['synchronous_unmount'] = True
        vm.run('mount -t jffs2 -o ro /dev/mtdblock1 /tmp/whiteout-fs && '
               'test "$(cat /tmp/whiteout-fs/sentinel)" = ' + FIXTURE_VALUE +
               ' && umount /tmp/whiteout-fs && sync && sleep 1')
        checks['saved_file_after_remount'] = True
        checks['clean_kernel_unmount'] = not re.search(BUSY_INODE, vm.output)
        checks['kernel_healthy'] = not any(value in vm.output for value in FAULTS)
        result = dict(checks=checks, busy_inode_warnings=len(re.findall(BUSY_INODE, vm.output)))
        save(directory / 'direct.json', result)
        return result
    finally:
        vm.close()


def handoff(kernel, rootfs, overlay, directory):
    validate = ('#!/bin/sh\n[ "$1" = ' + FIXTURE_IMAGE + ' ] || exit 1\n' +
                "printf '%s\\n' '" + json.dumps(dict(valid=True, forceable=False, allow_backup=True)) +
                "'\n")
    payload = '''#!/bin/sh
awk '$2 == "/" { print "JFFS2_RAM_ROOT=" $3 }' /proc/mounts
if grep -qE ' /(overlay|mnt|rom)(/[^ ]+)? ' /proc/mounts; then
    echo JFFS2_OLD_MOUNTS_REMAIN
else
    echo JFFS2_PIVOT_CLEAR
fi
test "$(cat /proc/1/comm)" = upgraded && echo JFFS2_PID1_UPGRADED
echo JFFS2_HANDOFF_DONE
sync
reboot -f
'''
    checks = {}
    vm = VM(kernel, rootfs, directory / 'handoff', overlay, network=[])
    try:
        ready(vm)
        vm.run("printf '%s\\n' " + FIXTURE_VALUE + ' > ' + FIXTURE_FILE)
        upload(vm, '/usr/libexec/validate_firmware_image', validate.encode())
        upload(vm, '/tmp/jffs2-handoff', payload.encode())
        vm.run('touch ' + FIXTURE_IMAGE + '; . /lib/functions.sh; include /lib/upgrade; '
               'install_bin /sbin/upgraded; test -x /tmp/root/sbin/upgraded && sync')
        request = json.dumps(dict(prefix='/tmp/root', path=FIXTURE_IMAGE,
                                  command='exec /bin/ash /tmp/jffs2-handoff'), separators=(',', ':'))
        command = ('ubus call system sysupgrade ' + shlex.quote(request) + '\r').encode()
        offset = len(vm.output)
        for start in range(0, len(command), 48):
            vm.serial.sendall(command[start:start + 48])
            time.sleep(.01)
        deadline = time.monotonic() + 150
        while time.monotonic() < deadline:
            vm.read()
            log = vm.output[offset:]
            if b'Reboot failed -- System halted' in log:
                break
            if vm.proc.poll() is not None:
                vm.read()
                break
        else:
            raise RuntimeError('RAM handoff did not reach a terminal marker')
        log = vm.output[offset:].replace(b'\r', b'')
        checks['tmpfs_root'] = b'\nJFFS2_RAM_ROOT=tmpfs\n' in log
        checks['original_mounts_released'] = b'\nJFFS2_PIVOT_CLEAR\n' in log
        checks['pid1_is_upgraded'] = b'\nJFFS2_PID1_UPGRADED\n' in log
        checks['ram_payload_completed'] = b'\nJFFS2_HANDOFF_DONE\n' in log
        checks['clean_jffs2_unmount'] = not re.search(BUSY_INODE, log)
        checks['read_only_remount'] = b'on /overlay failed: Resource busy' not in log
        checks['kernel_healthy'] = not any(value in log for value in FAULTS)
        checks['malta_reset_reached'] = b'Reboot failed -- System halted' in log
        result = dict(checks=checks, busy_inode_warnings=len(re.findall(BUSY_INODE, log)))
    finally:
        vm.close()
    vm = VM(kernel, rootfs, directory / 'after-handoff', overlay, network=[])
    try:
        ready(vm)
        vm.run('test "$(cat ' + FIXTURE_FILE + ')" = ' + FIXTURE_VALUE + ' && sync')
        checks['configuration_on_fresh_boot'] = True
    finally:
        vm.close()
    save(directory / 'handoff.json', result)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kernel', type=Path, required=True)
    parser.add_argument('--rootfs', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    rootfs, overlay, report = inputs(args.kernel, args.output, args.rootfs)
    report['scope'] = ('Actual HG1 SquashFS with a substitute Malta MIPS kernel. '
                       'A dedicated virtual JFFS2 medium exercises renameat2 and unmount. '
                       'The actual procd RAM handoff uses a synthetic image validator and a '
                       'RAM payload that reports mounts and reboots. Configuration is checked '
                       'on a fresh VM boot with the same virtual overlay.')
    report['hardware_tested'] = False
    try:
        medium = probe_binary(args.output)
        report['direct'] = direct(args.kernel, rootfs, overlay, args.output, medium)
        report['handoff'] = handoff(args.kernel, rootfs, overlay, args.output)
        report['status'] = 'PASS' if all(
            value for case in ('direct', 'handoff') for value in report[case]['checks'].values()) else 'FAIL'
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        report['status'] = 'FAIL'
        report['error'] = str(error)
        raise
    finally:
        save(args.output / 'qemu-jffs2.json', report)
    print(json.dumps(report, indent=2))
    return 0 if report['status'] == 'PASS' else 1


if __name__ == '__main__':
    raise SystemExit(main())
