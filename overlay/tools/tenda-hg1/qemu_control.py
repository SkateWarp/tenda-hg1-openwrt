#!/usr/bin/env python3
"""Run the actual HG1 userspace on an isolated Malta software-control kernel.

This kernel MUST NOT be installed on an HG1. It emulates the Lexra TLS access
in the CPU exception handler, not the RTL9602C, its flash, GPON or L34 engines.
Only private files are written. No host network interfaces are changed.
"""
import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import socket
import ssl
import subprocess as sp
import time
import uuid
import urllib.request
import urllib.error

ROOT = Path(__file__).resolve().parents[2]
FRAGMENT = Path(__file__).resolve().with_name('qemu-control.config')


def record(path):
    return {'bytes': path.stat().st_size,
            'sha256': hashlib.sha256(path.read_bytes()).hexdigest()}


def save(path, value):
    path.write_text(json.dumps(value, indent=2) + '\n')


def unique(items):
    items = list(items)
    if len(items) != 1:
        raise RuntimeError('Expected one input, got ' + repr(items))
    return items[0]


def build(directory, jobs):
    directory.mkdir(parents=True, exist_ok=False)
    source = unique((ROOT/'build_dir').glob('target-*/linux-realtek-luna_taroko/linux-6.18.*'))
    toolchain = unique((ROOT/'staging_dir').glob('toolchain-mips_mips32_gcc-*_musl'))
    target = unique((ROOT/'staging_dir').glob('target-mips_mips32_musl'))
    linux = directory/'linux'
    cmd = ['rsync', '-a', '--exclude=*.o', '--exclude=*.a', '--exclude=*.ko',
           '--exclude=.*.cmd', '--exclude=/vmlinux', '--exclude=/vmlinux.*', '--exclude=.git',
           str(source)+'/', str(linux)+'/']
    sp.run(cmd, check=True)
    for required in ('arch/mips/kernel/vmlinux.lds.S', 'include/asm-generic/vmlinux.lds.h'):
        if not (linux/required).is_file():
            raise RuntimeError('Source copy lost '+required)
    cross = str(toolchain/'bin/mips-openwrt-linux-musl-')
    make = ['make', 'ARCH=mips', 'CROSS_COMPILE='+cross]
    env = dict(os.environ, STAGING_DIR=str(target), KBUILD_BUILD_USER='hg1-control',
               KBUILD_BUILD_HOST='qemu', KBUILD_BUILD_TIMESTAMP='Thu Nov 12 00:00:00 UTC 2026')
    # mrproper runs only in the new copy; never clean the actual HG1 build.
    with (directory/'configure.log').open('w') as log:
        sp.run(make+['mrproper'], cwd=linux, env=env, stdout=log, stderr=sp.STDOUT, check=True)
        config = (ROOT/'artifacts/hg1/kernel.config').read_text()
        (linux/'.config').write_text(re.sub(r'=m$', '=y', config, flags=re.M))
        sp.run(['scripts/kconfig/merge_config.sh', '-m', '.config', str(FRAGMENT)],
               cwd=linux, env=env, stdout=log, stderr=sp.STDOUT, check=True)
        sp.run(make+['olddefconfig'], cwd=linux, env=env, stdout=log, stderr=sp.STDOUT, check=True)
    required = ('CONFIG_MIPS_MALTA=y', 'CONFIG_CPU_MIPS32_R1=y',
                'CONFIG_MIPS_LXC0_TP_EMULATE=y', 'CONFIG_VIRTIO_NET=y',
                'CONFIG_VIRTIO_BLK=y', 'CONFIG_MTD_PHRAM=y', 'CONFIG_MTD_BLOCK2MTD=y')
    effective = (linux/'.config').read_text().splitlines()
    if not all(s in effective for s in required) or 'CONFIG_REALTEK_LUNA=y' in effective:
        raise RuntimeError('Control-kernel configuration does not match the intended machine')
    with (directory/'build.log').open('w') as log:
        sp.run(make+['-j'+str(jobs), 'vmlinux'], cwd=linux, env=env,
               stdout=log, stderr=sp.STDOUT, check=True)
    save(directory/'build.json', {
        'status': 'PASS', 'installable_on_hg1': False, 'source_tree': str(source),
        'upstream_commit': sp.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip(),
        'kernel': record(linux/'vmlinux'), 'config': record(linux/'.config'),
        'hg1_config': record(ROOT/'artifacts/hg1/kernel.config'), 'fragment': record(FRAGMENT),
        'tls_handler': record(source/'arch/mips/kernel/traps.c'),
        'reference': 'target/linux/realtek-luna/virt/config-default',
        'scope': 'Malta MIPS32r1 big endian, network builtins, Lexra TLS instruction emulation only'})
    print(linux/'vmlinux', flush=True)


class VM:
    """Bounded serial controller; its only writable guest medium is overlay.bin."""
    def __init__(self, kernel, rootfs, directory, overlay, network=None, http_port=None):
        self.directory = directory
        directory.mkdir(parents=True, exist_ok=False)
        self.log = (directory/'console.log').open('wb')
        self.output = b''
        self.serial = None
        self.proc = None
        serial_path = directory/'serial.sock'
        # SquashFS can read the final page beyond its last metadata byte.
        # Pad only the disposable disk copy to a whole page;
        # the report continues to hash the exact firmware SquashFS payload.
        root_disk = directory/'rootfs.disk'
        data = rootfs.read_bytes()
        root_disk.write_bytes(data + b'\xff' * (-len(data) % 4096))
        if len(str(serial_path).encode()) >= 104:
            raise ValueError('QEMU Unix socket path too long; use a shorter output directory')
        command = [shutil.which('qemu-system-mips') or 'qemu-system-mips',
                   '-M', 'malta', '-cpu', '4Kc', '-m', '32M', '-display', 'none',
                   '-vga', 'none', '-nic', 'none', '-monitor', 'none', '-no-reboot',
                   '-serial', 'unix:'+str(serial_path)+',server,nowait',
                   '-kernel', str(kernel), '-append',
                   'console=ttyS0,115200 mem=28M root=/dev/vda rootfstype=squashfs ro rootwait '
                   'block2mtd.block2mtd=/dev/vdb,4096,rootfs_data panic=0',
                   '-drive', 'file='+str(root_disk)+',if=none,format=raw,readonly=on,id=rootfs',
                   '-device', 'virtio-blk-pci,drive=rootfs',
                   '-drive', 'file='+str(overlay)+',if=none,format=raw,id=overlay',
                   '-device', 'virtio-blk-pci,drive=overlay']
        if network is None:
            if http_port is None:
                raise ValueError('A localhost HTTP port is required for user networking')
            network = ['-netdev', 'user,id=lan,restrict=on,net=192.168.1.0/24,'
                       'hostfwd=tcp:127.0.0.1:%d-192.168.1.12:443' % http_port,
                       '-device', 'virtio-net-pci,netdev=lan,mac=52:54:00:12:34:01,romfile=']
        command += network
        save(directory/'command.json', command)
        self.stderr = (directory/'qemu.log').open('wb')
        self.proc = sp.Popen(command, stdin=sp.DEVNULL, stdout=self.stderr, stderr=sp.STDOUT)
        (directory/'qemu.pid').write_text(str(self.proc.pid)+'\n')
        try:
            deadline = time.monotonic()+10
            self.serial = socket.socket(socket.AF_UNIX)
            self.serial.settimeout(.2)
            while True:
                try:
                    self.serial.connect(str(serial_path))
                    break
                except (FileNotFoundError, ConnectionRefusedError) as error:
                    if self.proc.poll() is not None or time.monotonic() > deadline:
                        raise RuntimeError(
                            'QEMU did not open serial; see '+str(directory/'qemu.log')
                        ) from error
                    time.sleep(.05)
        except BaseException:
            self.close()
            raise

    def read(self):
        try:
            data = self.serial.recv(65536)
        except socket.timeout:
            return b''
        if not data:
            return b''
        self.log.write(data)
        self.log.flush()
        self.output += data
        if len(self.output) > 16*1024*1024:
            raise RuntimeError('Control console exceeded 16 MiB')
        return data

    def boot(self, timeout=150):
        start = len(self.output)
        deadline = time.monotonic()+timeout
        enter_sent = False
        while time.monotonic() < deadline:
            self.read()
            if not enter_sent and b'Please press Enter' in self.output[start:]:
                self.serial.sendall(b'\r')
                enter_sent = True
            if re.search(rb'root@[^\r\n]+:[^\r\n]*# ', self.output[start:]):
                return
            if self.proc.poll() is not None:
                raise RuntimeError('QEMU exited during boot')
        raise RuntimeError('No guest shell before boot timeout')

    def run(self, command, timeout=60, check=True):
        tag = '__HG1_'+uuid.uuid4().hex+'__'
        start = len(self.output)
        # Match only a standalone completion line, never the echoed command.
        script = '( '+command+" ); _hg1_rc=$?; printf '\\n"+tag+":%s\\n' \"$_hg1_rc\"\r"
        # The actual target BusyBox line editor is limited to 512 bytes.
        # Upload long scripts in small, shell-quoted chunks; do not modify the
        # firmware or silently truncate the command under test.
        if len(script.encode()) > 450:
            path = '/tmp/qemu-command-'+uuid.uuid4().hex+'.sh'
            self.run(': > '+path, timeout=timeout)
            for offset in range(0, len(command), 64):
                self.run("printf '%s' "+shlex.quote(command[offset:offset+64])+' >> '+path,
                         timeout=timeout)
            return self.run('sh '+path+'; _hg1_script_rc=$?; rm -f '+path+
                            '; exit "$_hg1_script_rc"', timeout=timeout, check=check)
        # Pace UART input: QEMU's socket can accept a long command faster than
        # the emulated UART/guest can drain it, silently dropping its tail.
        data = script.encode()
        for offset in range(0, len(data), 48):
            self.serial.sendall(data[offset:offset+48])
            time.sleep(.01)
        pattern = re.compile(rb'(?:^|\n)'+tag.encode()+rb':([0-9]+)\r?\n')
        deadline = time.monotonic()+timeout
        while time.monotonic() < deadline:
            self.read()
            data = self.output[start:]
            match = pattern.search(data)
            if match:
                result = data[:match.start()].decode(errors='replace')
                if check and int(match[1]):
                    raise RuntimeError('Guest command failed (%s): %s\n%s' %
                                       (match[1].decode(), command, result[-5000:]))
                return result
            if self.proc.poll() is not None:
                raise RuntimeError('QEMU exited before command completed: '+command)
        raise RuntimeError('Guest command timeout: '+command)

    def reboot_to_exit(self):
        self.serial.sendall(b'reboot\r')
        deadline = time.monotonic()+45
        while time.monotonic() < deadline:
            self.read()
            if self.proc.poll() is not None:
                if self.proc.returncode != 0:
                    raise RuntimeError('QEMU reboot exit '+str(self.proc.returncode))
                return
        raise RuntimeError('Orderly guest reboot timed out')

    def close(self):
        if self.proc and self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=5)
            except sp.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=5)
        if self.serial:
            self.serial.close()
        self.log.close()
        if hasattr(self, 'stderr'):
            self.stderr.close()


def inputs(kernel, directory, rootfs_source=None, overlay_bytes=1024 * 1024):
    directory.mkdir(parents=True, exist_ok=False)
    rootfs = directory/'rootfs.bin'
    shutil.copyfile(rootfs_source or ROOT/'artifacts/hg1/unsigned-rootfs.bin', rootfs)
    if rootfs.stat().st_size > 0x480000:
        raise ValueError('Rootfs exceeds the largest HG1 single-slot root partition')
    if overlay_bytes not in (0x100000, 0x1a0000):
        raise ValueError('Unsupported HG1 overlay geometry')
    overlay = directory/'overlay.bin'
    overlay.write_bytes(bytes.fromhex('deadc0de') + b'\xff' * (overlay_bytes-4))
    report = {'status': 'RUNNING', 'kernel': record(kernel), 'rootfs': record(rootfs),
              'vm_ram_mib': 32, 'kernel_ram_mib': 28, 'initial_overlay': record(overlay),
              'full_hg1_firmware_boot_verified': False, 'hardware_tested': False,
              'scope': 'Actual HG1 SquashFS userspace; substitute Malta kernel, VirtIO Ethernet '
                       f'with a read-only VirtIO root disk and a {overlay_bytes // 1024} KiB block2mtd file. '
                       'No GPON/RTL8290B/L34/NOR emulation.'}
    return rootfs, overlay, report


def smoke(kernel, directory):
    rootfs, overlay, report = inputs(kernel, directory)
    report['checks'] = []
    vm = None
    try:
        with socket.socket() as reserve:
            reserve.bind(('127.0.0.1', 0))
            port = reserve.getsockname()[1]
        marker = uuid.uuid4().hex
        certificate = None
        for index in (1, 2):
            vm = VM(kernel, rootfs, directory/('boot-'+str(index)), overlay, http_port=port)
            vm.boot()
            # Services and first-boot JFFS2 migration finish after the shell starts.
            vm.run("for i in $(seq 1 100); do grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && pidof netifd >/dev/null && pidof uhttpd >/dev/null && pidof rpcd >/dev/null && break; sleep 1; done; grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && pidof netifd >/dev/null && pidof uhttpd >/dev/null && pidof rpcd >/dev/null && ! pidof ont-httpd", timeout=120)
            vm.run('uname -a; cat /proc/mounts; cat /proc/meminfo; ubus call system board; nft list tables; ps')
            report['checks'].append({'name': 'boot%d_procd_netifd_uhttpd_rpcd_jffs2' % index, 'pass': True})
            deadline = time.monotonic()+120
            while True:
                try:
                    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}),
                        urllib.request.HTTPSHandler(context=ssl._create_unverified_context()))
                    try:
                        response = opener.open('https://127.0.0.1:%d/cgi-bin/luci/' % port, timeout=30)
                    except urllib.error.HTTPError as error:
                        if error.code != 403:
                            raise
                        response = error
                    with response:
                        body = response.read()
                        assert response.status in (200, 403) and b'<!doctype html>' in body.lower()
                        if response.status == 403:
                            assert b'luci_username' in body and b'luci_password' in body
                        response_code = response.status
                    break
                except OSError:
                    if time.monotonic() > deadline:
                        raise
                    vm.read()
                    time.sleep(.2)
            report['checks'].append({'name': 'boot%d_luci_https_entry' % index, 'pass': True,
                                     'http_status': response_code,
                                     'bytes': len(body), 'sha256': hashlib.sha256(body).hexdigest()})
            pem = ssl.get_server_certificate(('127.0.0.1', port))
            current = hashlib.sha256(ssl.PEM_cert_to_DER_cert(pem)).hexdigest()
            if certificate is not None:
                if current != certificate:
                    raise RuntimeError('LuCI certificate changed across the persistent reboot')
                report['checks'].append({'name': 'generated_https_certificate_survives_reboot', 'pass': True,
                                         'certificate_sha256': current})
            certificate = current
            if index == 1:
                vm.run("touch /etc/config/hg1_qemu_control; uci set hg1_qemu_control.state=marker; "
                       "uci set hg1_qemu_control.state.value="+marker+"; uci commit hg1_qemu_control; sync")
            else:
                vm.run('test "$(uci get hg1_qemu_control.state.value)" = '+shlex.quote(marker))
                report['checks'].append({'name': 'uci_survives_orderly_guest_reboot', 'pass': True})
            vm.reboot_to_exit()
            if any(s in vm.output for s in (b'Kernel panic', b'Out of memory:', b'oom-kill:', b'CPU 0 Unable to handle')):
                raise RuntimeError('Kernel fault or OOM in control console')
            vm.close()
            vm = None
        report['status'] = 'PASS'
        report['final_overlay'] = record(overlay)
    except BaseException as error:
        report['status'] = 'FAIL'
        report['error'] = str(error)
        raise
    finally:
        if vm:
            vm.close()
        report['finished_utc'] = datetime.datetime.now(datetime.timezone.utc).isoformat()
        save(directory/'qemu-control.json', report)
    print(json.dumps(report, indent=2), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='action', required=True)
    compile_parser = sub.add_parser('build')
    compile_parser.add_argument('--workdir', type=Path, required=True)
    compile_parser.add_argument('--jobs', type=int, default=12)
    smoke_parser = sub.add_parser('smoke')
    smoke_parser.add_argument('--kernel', type=Path, required=True)
    smoke_parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if args.action == 'build':
        build(args.workdir.resolve(), args.jobs)
    else:
        smoke(args.kernel.resolve(), args.output.resolve())


if __name__ == '__main__':
    main()
