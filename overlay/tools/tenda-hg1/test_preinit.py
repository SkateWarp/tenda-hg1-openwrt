#!/usr/bin/env python3
"""Exercise the actual HG1 preinit wrapper; mounts and devices are plain files."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
HOOK = ROOT/'target/linux/realtek-luna/base-files/lib/preinit/79_hg1_overlay'
ROM = '/dev/root / squashfs ro,relatime 0 0\n'
PERSISTENT = '/dev/mtdblock6 /overlay jffs2 rw,noatime 0 0\noverlayfs:/overlay / overlay rw,noatime 0 0\n'
RAM = 'overlayfs:/tmp/root / overlay rw,noatime 0 0\n'


def exercise(source, board=b'tenda,hg1\0realtek,rtl9602c\0', mounts=ROM,
             arguments=('start',), start_rc=0, ram_rc=0, ram_mounts=True, restore_rc=0, shell=('/bin/sh',)):
    with tempfile.TemporaryDirectory(prefix='hg1-preinit-') as td:
        root = Path(td)
        (root/'compatible').write_bytes(board)
        (root/'mounts').write_text(mounts)
        (root/'calls').touch()
        (root/'mtd6').write_bytes(b'\x85\x19\x03\x20')
        (root/'hg1.sh').write_text('HG1_DEV="$HG1_TEST"\nhg1_layout_check() { return 0; }\n')
        (root/'hg1-config.sh').write_text('hg1_config_mount() { return "$RESTORE_RC"; }\n')
        # Replace paths only; control flow is the actual shipped shell code.
        script = source.replace('/sbin/mount_root', 'fake_mount_root')
        script = script.replace('/sys/firmware/devicetree/base/compatible', str(root/'compatible'))
        script = script.replace('/proc/mounts', str(root/'mounts'))
        for name in ('hg1.sh', 'hg1-config.sh'):
            script = script.replace('/lib/upgrade/' + name, str(root/name))
        script += r'''
fake_mount_root() {
    printf 'call' >> "$HG1_TEST/calls"
    for arg in "$@"; do printf ' <%s>' "$arg" >> "$HG1_TEST/calls"; done
    printf '\n' >> "$HG1_TEST/calls"
    if [ "${1:-}" = ram ]; then
        [ "$RAM_MOUNTS" = 1 ] && printf 'overlayfs:/tmp/root / overlay rw,noatime 0 0\n' > "$HG1_TEST/mounts"
        return "$RAM_RC"
    fi
    return "$START_RC"
}
mount_root "$@"
'''
        result = subprocess.run([*shell, '-c', script, 'preinit-test', *arguments],
                                env=dict(os.environ, HG1_TEST=td, START_RC=str(start_rc),
                                         RAM_RC=str(ram_rc), RAM_MOUNTS=str(int(ram_mounts)),
                                         RESTORE_RC=str(restore_rc)),
                                capture_output=True, text=True, timeout=5)
        return result, (root/'calls').read_text(), (root/'mounts').read_text()


class PreinitTests(unittest.TestCase):
    def check_case(self, expected_calls, expected_rc=0, **kwargs):
        # Both a POSIX shell and BusyBox ash: the target uses the latter.
        for shell in (('/bin/sh',), ('/usr/bin/busybox', 'ash')):
            with self.subTest(shell=shell):
                result, calls, mounts = exercise(HOOK.read_text(), shell=shell, **kwargs)
                self.assertEqual(result.returncode, expected_rc, result.stderr)
                self.assertEqual(calls, expected_calls)
                if ' <ram>' in expected_calls and expected_rc == 0:
                    self.assertEqual(mounts, RAM)

    def test_false_success_without_overlay_uses_ram(self):
        # fstools start() ignores mount_overlay()'s failure and returns zero.
        self.check_case('call <start>\ncall <ram>\n')

    def test_explicit_mount_failure_uses_ram(self):
        self.check_case('call <start>\ncall <ram>\n', start_rc=7)

    def test_restore_failure_mounts_only_ram(self):
        self.check_case('call <ram>\n', restore_rc=7)

    def test_healthy_jffs2_is_preserved(self):
        self.check_case('call <start>\n', mounts=PERSISTENT)

    def test_first_boot_ram_is_not_mounted_twice(self):
        self.check_case('call <start>\n', mounts=RAM)

    def test_default_command_and_options_survive(self):
        self.check_case('call\ncall <ram>\n', arguments=())
        self.check_case('call <start> <compr=zlib noatime>\ncall <ram>\n',
                        arguments=('start','compr=zlib noatime'))

    def test_ram_failure_propagates(self):
        self.check_case('call <start>\ncall <ram>\n', expected_rc=19, ram_rc=19, ram_mounts=False)

    def test_false_ram_success_is_not_accepted(self):
        self.check_case('call <start>\ncall <ram>\n', expected_rc=1, ram_mounts=False)

    def test_other_board_and_prefix_are_unchanged(self):
        for board in (b'test,other\0',b'tenda,hg10\0',b''):
            self.check_case('call <start>\n', expected_rc=7, board=board, start_rc=7)

    def test_done_stop_and_ram_do_not_trigger_recovery(self):
        for arg in ('done','stop','ram'):
            self.check_case('call <'+arg+'>\n', arguments=(arg,))


if __name__ == '__main__': unittest.main()
