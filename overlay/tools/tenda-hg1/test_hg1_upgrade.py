#!/usr/bin/env python3
"""Validate actual HG1 update scripts against temporary files and faulting MTD mocks."""
import io
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import unittest
from flash_layout import END, LAYOUT, OVERLAY, OVERLAY_SIZE, PARTITIONS, ROOT as ROOT_OFFSET, START
from package_image import package
from test_check_image import kernel,rootfs
ROOT=Path(__file__).resolve().parents[2]
SCRIPT=ROOT/'target/linux/realtek-luna/base-files/lib/upgrade/hg1.sh'
CONFIG=SCRIPT.with_name('hg1-config.sh')

class Hg1UpgradeTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory(prefix='hg1-upgrade-')
        self.path=p=Path(self.temp.name)
        self.image=p/'upgrade.bin';self.factory=p/'factory.bin'
        (p/'kernel').write_bytes(kernel(payload=b'a'*1024+bytes(range(256))*3))
        (p/'root').write_bytes(rootfs())
        package(p/'kernel',p/'root',self.image,self.factory)
        self.archive=p/'config.tgz'
        self.build_config((
            ('etc/config/gpon', b'config identity\n\toption mode test\n'),
            ('etc/shadow', b'root:fixture:1:0:99999:7:::\n'),
            ('etc/extra settings', b'user addition\n'),
        ))
        (p/'world').write_text('base-files\nextra@local\n')
        (p/'rom-world').write_text('base-files\n')
        (p/'rom-etc').mkdir()
        (p/'rom-etc/shadow').write_text('root:factory:1:0:99999:7:::\nnew:*:1:0:99999:7:::\n')
        (p/'volume/upper/lib/apk/db').mkdir(parents=True)
        (p/'volume/upper/lib/apk/db/installed').write_text('old application catalogue\n')
        (p/'volume/work').mkdir()
        self.journal=p/'volume/.hg1-config'
        busybox=shutil.which('busybox')
        if busybox:
            for applet in ('tar','awk','gzip'):
                (p/applet).symlink_to(busybox)
        for name in ('sys','proc','dt','dev'): (p/name).mkdir()
        (p/'dt/compatible').write_bytes(b'tenda,hg1\0realtek,rtl9602c\0')
        (p/'dt/firmware-layout').write_bytes(LAYOUT.encode()+b'\0')
        (p/'proc/mounts').write_text('tmpfs / tmpfs rw 0 0\n')
        lines=['dev: size erasesize name']
        for i,(name,offset,size) in enumerate(PARTITIONS):
            d=p/'sys'/('mtd'+str(i));d.mkdir()
            for k,v in {'name':name,'offset':offset,'size':size,'erasesize':4096,'flags':'0x800' if i<4 else '0xc00'}.items():
                (d/k).write_text(str(v)+'\n')
            (p/'dev'/('mtd'+str(i))).write_bytes((b'protected' if i<4 else b'old-config')*10)
            lines.append(f'mtd{i}: {size:08x} 00001000 "{name}"')
        (p/'proc/mtd').write_text('\n'.join(lines)+'\n')
        (p/'mtd').write_text(f'''#!/usr/bin/python3
import os,sys
from pathlib import Path
p=Path(os.environ['HG1_TEST']);args=sys.argv[1:];d=Path(args[-1])
assert d.parent==p/'dev' and d.name in ('mtd4','mtd5','mtd6')
with (p/'calls').open('a') as f:f.write(' '.join(args)+'\\n')
if os.environ.get('FAIL_MTD')==d.name:sys.exit(1)
if args[0]=='erase':d.write_bytes(b'\\xff'*{OVERLAY_SIZE})
else:
 data=sys.stdin.buffer.read();d.write_bytes(data)
 if os.environ.get('BAD_READBACK')==d.name:d.write_bytes(b'!'+data[1:])
''');(p/'mtd').chmod(0o700)
    def tearDown(self):self.temp.cleanup()
    def build_config(self,contents):
        with tarfile.open(self.archive, 'w:gz') as tar:
            for name, data in contents:
                info=tarfile.TarInfo(name)
                info.mode=0o600
                if isinstance(data, str):
                    info.type=tarfile.SYMTYPE
                    info.linkname=data
                    tar.addfile(info)
                else:
                    info.size=len(data)
                    tar.addfile(info, io.BytesIO(data))
    def run_shell(self,command='hg1_upgrade_check',**env):
        script=r'''
. "$HG1_SOURCE"
. "$HG1_CONFIG"
HG1_SYS="$HG1_TEST/sys";HG1_DEV="$HG1_TEST/dev";HG1_DT="$HG1_TEST/dt";HG1_PROC="$HG1_TEST/proc"
HG1_APK_WORLD="$HG1_TEST/world";HG1_ROM_APK_WORLD="$HG1_TEST/rom-world";HG1_ROM_ETC="$HG1_TEST/rom-etc"
hg1_config_mount() {
    [ -z "$FAIL_CONFIG_STAGE" ] || return 1
    local action="$1"
    shift
    "$action" "$HG1_TEST/volume" "$@"
}
case "$HG1_COMMAND" in
    restore) hg1_config_mount hg1_config_restore_at "$HG1_DEV/mtd4" "$HG1_DEV/mtd5" ;;
    *) "$HG1_COMMAND" "$HG1_TEST/upgrade.bin" ;;
esac
'''
        return subprocess.run(['/bin/sh','-c',script],env=dict(os.environ,PATH=str(self.path)+':/usr/bin:/bin',
            HG1_SOURCE=str(SCRIPT),HG1_CONFIG=str(CONFIG),HG1_TEST=str(self.path),HG1_COMMAND=command,**env),
            capture_output=True,timeout=20)
    def rewrite_tar(self,change):
        with tarfile.open(self.image) as tar:members=[(m,tar.extractfile(m).read()) for m in tar.getmembers()]
        members=change(members)
        with tarfile.open(self.image,'w') as tar:
            for member,data in members:
                member.size=len(data);tar.addfile(member,io.BytesIO(data))
    def test_package_preserves_entire_protected_region_by_exclusion(self):
        data=self.factory.read_bytes();self.assertEqual(len(data),END-START)
        self.assertEqual(data[:len((self.path/'kernel').read_bytes())],(self.path/'kernel').read_bytes())
        self.assertEqual(data[ROOT_OFFSET-START:ROOT_OFFSET-START+len((self.path/'root').read_bytes())],(self.path/'root').read_bytes())
        self.assertEqual(data[OVERLAY-START:OVERLAY-START+4],bytes.fromhex('deadc0de'))
        self.assertEqual(data[OVERLAY-START+4:],b'\xff'*(END-OVERLAY-4))
    def test_good_image_preflight_has_no_writes(self):
        r=self.run_shell();self.assertEqual(r.returncode,0,r.stderr);self.assertFalse((self.path/'calls').exists())
    def test_legacy_geometry_is_rejected_before_writing(self):
        (self.path/'dt/firmware-layout').write_bytes(b'hg1-stock-single-v2\0')
        self.assertNotEqual(self.run_shell('hg1_upgrade_write').returncode,0)
        self.assertFalse((self.path/'calls').exists())
    def test_each_partition_geometry_and_protection_is_checked(self):
        for index in range(7):
            for key in ('name','offset','size','erasesize','flags'):
                with self.subTest(index=index,key=key):
                    p=self.path/f'sys/mtd{index}/{key}';old=p.read_bytes();p.write_text('bad-name\n' if key=='name' else str((int(old,0)^1024) if key=='flags' else int(old)+4096)+'\n')
                    self.assertNotEqual(self.run_shell().returncode,0);p.write_bytes(old)
        self.assertFalse((self.path/'calls').exists())
    def test_old_layout_rejected(self):
        (self.path/'dt/firmware-layout').write_text('hg1-stock-single-v1')
        self.assertNotEqual(self.run_shell().returncode,0)
    def test_corrupt_payload_rejected_before_flash(self):
        self.rewrite_tar(lambda ms:[(m,b'x'+d[1:] if m.name.endswith('/root') else d) for m,d in ms])
        self.assertNotEqual(self.run_shell('hg1_upgrade_write').returncode,0)
        self.assertFalse((self.path/'calls').exists())
    def test_duplicate_archive_member_rejected(self):
        self.rewrite_tar(lambda ms:ms+[ms[-1]])
        self.assertNotEqual(self.run_shell().returncode,0)
    def test_unsafe_archive_member_rejected(self):
        def change(ms):ms[0][0].name='../../CONTROL';return ms
        self.rewrite_tar(change);self.assertNotEqual(self.run_shell().returncode,0)
    def test_upgrade_keeps_overlay_and_all_boot_factory_bytes(self):
        before=[(self.path/f'dev/mtd{i}').read_bytes() for i in range(7)]
        r=self.run_shell('hg1_upgrade_write',UPGRADE_BACKUP=str(self.archive))
        self.assertEqual(r.returncode,0,r.stderr)
        for i in (0,1,2,3,6):self.assertEqual(before[i],(self.path/f'dev/mtd{i}').read_bytes())
        calls=(self.path/'calls').read_text().splitlines();self.assertTrue(calls[0].endswith('mtd5'));self.assertTrue(calls[1].endswith('mtd4'))
        self.assertTrue((self.journal/'ready').is_file())
        self.assertEqual((self.journal/'config.tgz').read_bytes(), self.archive.read_bytes())
    def test_archive_or_overlay_failure_refuses_payload_writes(self):
        r=self.run_shell('hg1_upgrade_write',UPGRADE_BACKUP=str(self.archive),FAIL_CONFIG_STAGE='1')
        self.assertNotEqual(r.returncode,0)
        self.archive.write_bytes(b'incomplete')
        r=self.run_shell('hg1_upgrade_write',UPGRADE_BACKUP=str(self.archive))
        self.assertNotEqual(r.returncode,0)
        self.assertFalse((self.path/'calls').exists())
        self.assertFalse((self.journal/'ready').exists())
    def test_old_database_and_symlink_ancestor_are_refused_before_flash(self):
        invalid_entries = [
            (('lib/apk/db/installed', b'old'),),
            (('etc/redirect','/tmp'), ('etc/redirect/config', b'outside')),
            (('etc','/tmp'),),
            (('etc/dup',b'first'), ('etc/dup', b'second')),
        ]
        for members in invalid_entries:
            with self.subTest(members=members):
                self.build_config(members)
                r=self.run_shell('hg1_upgrade_write',UPGRADE_BACKUP=str(self.archive))
                self.assertNotEqual(r.returncode,0,r.stderr)
                self.assertFalse((self.path/'calls').exists())
    def test_only_matching_firmware_consumes_backup(self):
        p=self.path
        r=self.run_shell('hg1_upgrade_write',UPGRADE_BACKUP=str(self.archive),FAIL_MTD='mtd4')
        self.assertNotEqual(r.returncode,0,r.stderr)
        self.assertTrue((self.journal/'ready').exists())
        r=self.run_shell('restore')
        self.assertEqual(r.returncode,0,r.stderr)
        self.assertTrue((self.journal/'ready').exists())
        self.assertTrue((p/'volume/upper/lib/apk/db/installed').exists())
    def test_restore_retries_from_independent_archive_and_keeps_user_accounts(self):
        p=self.path
        upper=p/'volume/upper'
        r=self.run_shell('hg1_upgrade_write',UPGRADE_BACKUP=str(self.archive))
        self.assertEqual(r.returncode,0,r.stderr)
        backup=self.journal/'config.tgz'
        data=backup.read_bytes()
        backup.write_bytes(data[:-2])
        r=self.run_shell('restore')
        self.assertNotEqual(r.returncode,0,r.stderr)
        self.assertTrue((upper/'lib/apk/db/installed').exists())
        backup.write_bytes(data)
        # A cut after clearing the old upper leaves an incomplete restoration.
        shutil.rmtree(upper)
        (upper/'etc').mkdir(parents=True)
        (upper/'etc/shadow').write_text('incomplete')
        r=self.run_shell('restore')
        self.assertEqual(r.returncode,0,r.stderr)
        self.assertEqual((upper/'etc/config/gpon').read_bytes(), b'config identity\n\toption mode test\n')
        self.assertEqual((upper/'etc/extra settings').read_bytes(), b'user addition\n')
        self.assertEqual((upper/'etc/shadow').read_text(),
                         'root:fixture:1:0:99999:7:::\nnew:*:1:0:99999:7:::\n')
        self.assertEqual((upper/'etc/backup/apk-world.before-upgrade').read_text(), 'extra@local\n')
        self.assertFalse((upper/'lib/apk/db/installed').exists())
        self.assertEqual(os.readlink(p/'volume/.fs_state'),'2')
        self.assertFalse(self.journal.exists())
        (upper/'etc/next-boot').write_text('post-upgrade')
        r=self.run_shell('restore')
        self.assertEqual(r.returncode,0,r.stderr)
        self.assertEqual((upper/'etc/next-boot').read_text(),'post-upgrade')
    def test_restore_marks_only_archived_settings_for_first_boot(self):
        self.build_config((
            ('etc/config/network', b"config interface 'lan'\n"),
            ('etc/config/system', 'custom-system'),
            ('etc/uci-defaults/99-hg1-kept-firewall', b'echo obsolete'),
        ))
        result = self.run_shell('hg1_upgrade_write', UPGRADE_BACKUP=str(self.archive))
        self.assertEqual(result.returncode, 0, result.stderr)
        result = self.run_shell('restore')
        self.assertEqual(result.returncode, 0, result.stderr)
        defaults = self.path / 'volume/upper/etc/uci-defaults'
        self.assertEqual(sorted(p.name for p in defaults.iterdir()),
                         ['99-hg1-kept-network', '99-hg1-kept-system'])
        self.assertTrue(all(p.read_bytes() == b'' for p in defaults.iterdir()))

    def test_restore_rejects_redirected_defaults_before_writing(self):
        for path in ('etc/uci-defaults', 'etc/uci-defaults/99-hg1-kept-network/child'):
            with self.subTest(path=path):
                self.build_config(((path, 'outside'), ('etc/config/network', b'fixture')))
                result = self.run_shell('hg1_upgrade_write', UPGRADE_BACKUP=str(self.archive))
                self.assertNotEqual(result.returncode, 0)
                self.assertFalse((self.path / 'calls').exists())

    def test_clean_upgrade_honours_device_local_optical_state(self):
        volume = self.path / 'volume'
        record = volume / '.gpon-dis-state'
        record.write_bytes(b'unit-local disabled record')
        overlay = self.path / 'dev/mtd6'
        baseline = overlay.read_bytes()
        result = self.run_shell('hg1_upgrade_write', UPGRADE_BACKUP='')
        self.assertEqual(result.returncode, 0, result.stderr)
        calls = (self.path / 'calls').read_text().splitlines()
        self.assertEqual(len(calls), 2)
        self.assertEqual([call.split('/')[-1] for call in calls], ['mtd5', 'mtd4'])
        self.assertEqual(overlay.read_bytes(), baseline)
        self.assertTrue((self.journal / 'ready').is_file())
        self.assertTrue((volume / 'upper/lib/apk/db/installed').exists())
        result = self.run_shell('restore')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(list((volume / 'upper').iterdir()), [])
        self.assertEqual(record.read_bytes(), b'unit-local disabled record')
        self.assertFalse(self.journal.exists())

    def test_clean_upgrade_rejects_unmountable_overlay_before_writes(self):
        result = self.run_shell('hg1_upgrade_write', UPGRADE_BACKUP='', FAIL_CONFIG_STAGE='1')
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse((self.path / 'calls').exists())

    def test_write_failure_does_not_touch_kernel_or_overlay(self):
        r=self.run_shell('hg1_upgrade_write',FAIL_MTD='mtd5')
        self.assertNotEqual(r.returncode,0);self.assertEqual(len((self.path/'calls').read_text().splitlines()),1)
    def test_bad_readback_stops_before_kernel(self):
        r=self.run_shell('hg1_upgrade_write',BAD_READBACK='mtd5')
        self.assertNotEqual(r.returncode,0);self.assertEqual(len((self.path/'calls').read_text().splitlines()),1)
    def test_writes_refused_outside_ram_stage(self):
        for mount in ('/rom squashfs','/overlay jffs2'):
            (self.path/'proc/mounts').write_text('/dev/mtdblock5 '+mount+' rw 0 0\n')
            self.assertNotEqual(self.run_shell('hg1_upgrade_write').returncode,0)
            self.assertFalse((self.path/'calls').exists())
if __name__=='__main__':unittest.main()
