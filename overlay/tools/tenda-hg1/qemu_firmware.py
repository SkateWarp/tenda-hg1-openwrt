#!/usr/bin/env python3
"""Attempt the unchanged HG1 firmware in QEMU; no hardware or host init access.

4Kc matches the MIPS32 big-endian instruction subset, not the Lexra CPU or
RTL9602C board. A timeout/unsupported instruction is evidence of that limit,
not a successful firmware boot. Never execute this rootfs init on the host.
"""
import argparse
import hashlib
import json
from pathlib import Path
import resource
import shutil
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]


def record(path):
    return {'bytes': path.stat().st_size,
            'sha256': hashlib.sha256(path.read_bytes()).hexdigest()}


def bounded(command, directory, label, seconds=5):
    """Keep both elapsed time and trace size bounded, including fault loops."""
    console, trace = directory / (label + '.log'), directory / (label + '.trace')
    trace.unlink(missing_ok=True)
    def limits():
        resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
        resource.setrlimit(resource.RLIMIT_FSIZE, (4 * 1024**2, 4 * 1024**2))
    started = time.monotonic()
    reason = 'exited'
    with console.open('wb') as output:
        proc = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=output,
                                stderr=subprocess.STDOUT, preexec_fn=limits)
        try:
            while proc.poll() is None:
                if time.monotonic() - started > seconds:
                    reason = 'time_limit'; break
                if any(p.exists() and p.stat().st_size >= 3 * 1024**2
                       for p in (console, trace)):
                    reason = 'trace_limit'; break
                time.sleep(0.02)
        finally:
            if proc.poll() is None:
                proc.terminate()
            try: proc.wait(timeout=2)
            except subprocess.TimeoutExpired:
                proc.kill(); proc.wait(timeout=2)
    text = console.read_text(errors='replace')
    return {'command': command, 'exit_code': proc.returncode, 'termination': reason,
            'elapsed_seconds': round(time.monotonic() - started, 3),
            'linux_banner_on_console': 'Linux version ' in text,
            'console': console.name, 'trace': trace.name if trace.exists() else None,
            'console_tail': text[-2500:]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, default=ROOT/'artifacts/hg1/qemu')
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    kernels = list((ROOT/'build_dir').glob('target-*/linux-realtek-luna_taroko/linux-*/vmlinux'))
    if len(kernels) != 1:
        raise RuntimeError('No unique built HG1 kernel ELF')
    kernel = kernels[0]
    rootfs = ROOT/'artifacts/hg1/unsigned-rootfs.bin'
    system = shutil.which('qemu-system-mips')
    user = shutil.which('qemu-mips')
    if not system or not user:
        raise RuntimeError('Install qemu-system-mips and qemu-user first')
    version = subprocess.check_output([system, '--version'], text=True).splitlines()[0]
    cpu_help = subprocess.check_output([system, '-cpu', 'help'], text=True)
    machine_help = subprocess.check_output([system, '-machine', 'help'], text=True)
    (out/'cpu-models.txt').write_text(cpu_help)
    (out/'machine-models.txt').write_text(machine_help)
    attempts = []
    common = [system, '-cpu', '4Kc', '-m', '32M', '-nic', 'none',
              '-display', 'none', '-vga', 'none', '-monitor', 'none', '-serial', 'stdio',
              '-no-reboot', '-no-shutdown']
    for machine in ('malta', 'mipssim'):
        label = 'hg1-' + machine
        command = common + ['-M', machine, '-kernel', str(kernel),
                            '-append', 'console=ttyS0,115200 root=31:5 rootfstype=squashfs ro',
                            '-d', 'in_asm,int,guest_errors', '-D', str(out/(label+'.trace'))]
        if machine == 'malta':
            # Read-only attachment exercises the real payload, not a replacement
            # rootfs; the HG1 kernel still expects RTL9602C MTD, not Malta IDE.
            command += ['-drive', 'file='+str(rootfs)+',format=raw,if=ide,index=0,media=cdrom,readonly=on']
        result = bounded(command, out, label)
        result.update({'machine': machine, 'cpu': '4Kc', 'ram_mib': 32,
                       'rootfs_attachment_requested_read_only': machine == 'malta'})
        if 'requested regions overlap' in result['console_tail']:
            result['observed_limit'] = 'Malta PROM at physical 0x2000 overlaps the HG1 kernel ELF load segment'
        trace = (out/(label+'.trace')).read_text(errors='replace')
        if 'Invalid access at addr 0x18001300' in trace:
            result['observed_limit'] = 'Missing RTL9602C MMIO at 0x18001300; data bus exception in prom_init'
        attempts.append(result)
    with tempfile.TemporaryDirectory(prefix='hg1-qemu-rootfs-') as name:
        fs = Path(name)/'root'
        unsquashfs = ROOT/'staging_dir/host/bin/unsquashfs4'
        subprocess.run([str(unsquashfs), '-no-progress', '-no-xattrs', '-processors', '1',
                        '-dest', str(fs), str(rootfs), 'bin/busybox', 'lib'],
                       check=True, stdout=subprocess.DEVNULL)
        binary = fs/'bin/busybox'
        command = [user, '-cpu', '4Kc', '-L', str(fs), '-d', 'in_asm',
                   '-D', str(out/'hg1-busybox.trace'), str(binary), 'echo',
                   'HG1-TARGET-USERSPACE-REACHED']
        userspace = bounded(command, out, 'hg1-busybox')
        userspace['binary'] = record(binary)
        userspace['echo_reached'] = 'HG1-TARGET-USERSPACE-REACHED' in (out/'hg1-busybox.log').read_text(errors='replace')
        if userspace['exit_code'] == -4 and '0x40634000' in (out/'hg1-busybox.trace').read_text(errors='replace')[-1000:]:
            userspace['observed_limit'] = 'SIGILL at Lexra mflxc0 $3,$8 (0x40634000), the target musl TLS access'
        # Save the exact invocation with a placeholder for the temporary path.
        userspace['command'] = [s.replace(str(fs), '<extracted-rootfs>') for s in command]
    report = {'status': 'ATTEMPTED', 'emulator': version,
              'firmware_architecture': 'ELF32 big-endian MIPS, Lexra RLX5281/Taroko',
              'exact_cpu_model_available': any('rlx' in s.lower() or 'lexra' in s.lower()
                                               for s in cpu_help.splitlines()),
              'exact_board_model_available': 'rtl9602' in machine_help.lower(),
              'kernel': record(kernel), 'rootfs': record(rootfs),
              'full_firmware_boot_verified': False, 'hardware_tested': False,
              'system_attempts': attempts, 'target_userspace_attempt': userspace,
              'scope': 'Unmodified firmware attempted on available MIPS models. '
                       'Malta/MIPSsim are not RTL9602C hardware. No optical, flash, '
                       'Ethernet, L34 or persistence qualification.',
              'upstream_reference': 'https://www.qemu.org/docs/master/system/target-mips.html'}
    (out/'qemu-firmware.json').write_text(json.dumps(report, indent=2)+'\n')
    # Regenerate the readable note from this same run. Reusing the output
    # directory must not leave an earlier kernel hash beside a new report.
    evidence = ['Exact current HG1 kernel attempt; no physical board is emulated.',
                'Kernel SHA256: ' + report['kernel']['sha256']]
    for attempt in attempts:
        evidence.append(attempt['machine'] + ': ' +
                        attempt.get('observed_limit', 'See qemu-firmware.json'))
    evidence.append('Target QEMU-user: ' +
                    userspace.get('observed_limit', 'See qemu-firmware.json'))
    (out/'evidence.txt').write_text('\n'.join(evidence)+'\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
