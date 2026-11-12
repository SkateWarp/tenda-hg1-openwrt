#!/usr/bin/env python3
"""Validate actual HG1 update scripts against temporary files and faulting MTD mocks."""
import io
import os
from pathlib import Path
import subprocess
import tarfile
import tempfile
import unittest
from package_image import package,START,ROOT as ROOT_OFFSET,OVERLAY,END
from test_check_image import kernel,rootfs
ROOT=Path(__file__).resolve().parents[2]
SCRIPT=ROOT/'target/linux/realtek-luna/base-files/lib/upgrade/hg1.sh'

class Hg1UpgradeTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory(prefix='hg1-upgrade-')
        self.path=p=Path(self.temp.name)
        self.image=p/'upgrade.bin';self.factory=p/'factory.bin'
        (p/'kernel').write_bytes(kernel(payload=b'a'*1024+bytes(range(256))*3))
        (p/'root').write_bytes(rootfs())
        package(p/'kernel',p/'root',self.image,self.factory)
        for name in ('sys','proc','dt','dev'): (p/name).mkdir()
        (p/'dt/compatible').write_bytes(b'tenda,hg1\0realtek,rtl9602c\0')
        (p/'dt/firmware-layout').write_bytes(b'hg1-stock-single-v2\0')
        (p/'proc/mounts').write_text('tmpfs / tmpfs rw 0 0\n')
        lines=['dev: size erasesize name']
        for i,(name,offset,size) in enumerate((('boot',0,0x40000),('env',0x40000,0x2000),
                ('env2',0x42000,0x2000),('config',0x44000,0x32000),('k0',0x76000,0x20a000),
                ('r0',0x280000,0x480000),('rootfs_data',0x700000,0x100000))):
            d=p/'sys'/('mtd'+str(i));d.mkdir()
            for k,v in {'name':name,'offset':offset,'size':size,'erasesize':4096,'flags':'0x800' if i<4 else '0xc00'}.items():
                (d/k).write_text(str(v)+'\n')
            (p/'dev'/('mtd'+str(i))).write_bytes((b'protected' if i<4 else b'old-config')*10)
            lines.append(f'mtd{i}: {size:08x} 00001000 "{name}"')
        (p/'proc/mtd').write_text('\n'.join(lines)+'\n')
        (p/'mtd').write_text('''#!/usr/bin/python3
import os,sys
from pathlib import Path
p=Path(os.environ['HG1_TEST']);args=sys.argv[1:];d=Path(args[-1])
assert d.parent==p/'dev' and d.name in ('mtd4','mtd5','mtd6')
with (p/'calls').open('a') as f:f.write(' '.join(args)+'\\n')
if os.environ.get('FAIL_MTD')==d.name:sys.exit(1)
if args[0]=='erase':d.write_bytes(b'\\xff'*1048576)
else:
 data=sys.stdin.buffer.read();d.write_bytes(data)
 if os.environ.get('BAD_READBACK')==d.name:d.write_bytes(b'!'+data[1:])
''');(p/'mtd').chmod(0o700)
    def tearDown(self):self.temp.cleanup()
    def run_shell(self,command='hg1_upgrade_check',**env):
        script=r'''
. "$HG1_SOURCE"
HG1_SYS="$HG1_TEST/sys";HG1_DEV="$HG1_TEST/dev";HG1_DT="$HG1_TEST/dt";HG1_PROC="$HG1_TEST/proc"
"$HG1_COMMAND" "$HG1_TEST/upgrade.bin"
'''
        return subprocess.run(['/bin/sh','-c',script],env=dict(os.environ,PATH=str(self.path)+':/usr/bin:/bin',
            HG1_SOURCE=str(SCRIPT),HG1_TEST=str(self.path),HG1_COMMAND=command,**env),capture_output=True,timeout=10)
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
        r=self.run_shell('hg1_upgrade_write',UPGRADE_BACKUP='/tmp/config.tgz')
        self.assertEqual(r.returncode,0,r.stderr)
        for i in (0,1,2,3,6):self.assertEqual(before[i],(self.path/f'dev/mtd{i}').read_bytes())
        calls=(self.path/'calls').read_text().splitlines();self.assertTrue(calls[0].endswith('mtd5'));self.assertTrue(calls[1].endswith('mtd4'))
    def test_reset_erases_only_overlay_after_image_verification(self):
        r=self.run_shell('hg1_upgrade_write',UPGRADE_BACKUP='');self.assertEqual(r.returncode,0,r.stderr)
        calls=(self.path/'calls').read_text().splitlines();self.assertEqual(len(calls),4)
        self.assertEqual((self.path/'dev/mtd6').read_bytes(),bytes.fromhex('deadc0de'))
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
