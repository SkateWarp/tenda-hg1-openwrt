from pathlib import Path
import sys,json,datetime,hashlib
B=Path('/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware');L=Path('/home/anyelo/hg1-identity-fallback-20261116');E=Path('/mnt/e/ONT/hg1-identity-fallback-20261116')
sys.path.insert(0,str(B/'tools/tenda-hg1'))
from qemu_control import VM,record
root=L/'qemu-packages/rootfs.bin';overlay=L/'qemu-packages/overlay.bin'
report={'status':'RUNNING','rootfs':record(root),'persistent_overlay_before':record(overlay),'scope':'Continue the same successfully upgraded r9-to-r10 LuCI test overlay. Run strict fail-fast checks of actual production shell functions on MIPS BusyBox and an explicit failure-detection control. No HG1/GPON emulation.'}
vm=None
try:
 vm=VM(Path('/home/anyelo/hg1-qc-vlan-build2/linux/vmlinux'),root,L/'qemu-runtime-continuation',overlay,network=[])
 vm.boot()
 try:vm.run('( set -e; false; printf unreachable )')
 except RuntimeError as exc:
  assert 'Guest command failed' in str(exc)
  report['failed_shell_assertion_is_detected']=True
 else:raise AssertionError('A false shell assertion was accepted')
 vm.run('''( set -e
 test "$(apk query --installed --fields version --format json gpon-provision | jsonfilter -e '@[0].version')" = 1-r10
 . /lib/functions/onu-software-version.sh
 test ! -e /etc/build-id
 test "$(onu_software_version)" = OWRT-17e9e83
 printf '0123456789abcdef-dirty\\n' >/tmp/identity-build-id
 test "$(ONU_BUILD_ID=/tmp/identity-build-id onu_software_version)" = OWRT-0123456+
 printf 'not-a-build\\n' >/tmp/identity-build-id
 test "$(ONU_BUILD_ID=/tmp/identity-build-id onu_software_version)" = OWRT-17e9e83
 . /lib/functions.sh
 . /etc/init.d/gpon_provision
 config_load gpon
 source=manual; RTK_vendor_id=TEST; RTK_hw_ver=SavedRev; RTK_sn=TEST76543210
 test "$(hg1_identity_value sn)" = TEST01234567
 test "$(hg1_identity_value hw_ver)" = UserRev1
 test "$(hg1_identity_value sw_ver1)" = UserImage0
 test "$(hg1_identity_value sw_ver2)" = OWRT-17e9e83
 source=factory
 test "$(hg1_identity_value sw_ver1)" = OWRT-17e9e83
 test "$(hg1_identity_value hw_ver)" = SavedRev
 test "$(uci get gpon.identity.sw_ver1)" = UserImage0
 test "$(uci get gpon.optical.enabled)" = 0
 rm -f /tmp/identity-build-id
 )''')
 report['strict_installed_parser_and_partial_override_checks']=True
 report['automatic_version']='OWRT-17e9e83'
 vm.reboot_to_exit()
 report['orderly_reboot']=True;report['status']='PASS'
except BaseException as exc:
 report['status']='FAIL';report['error']=str(exc);raise
finally:
 if vm:vm.close()
 report['finished_at_utc']=datetime.datetime.now(datetime.timezone.utc).isoformat()
 (E/'qemu-runtime-continuation.json').write_text(json.dumps(report,indent=2)+'\n')
 print(json.dumps(report,indent=2))
