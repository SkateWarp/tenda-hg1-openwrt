from pathlib import Path
import sys,json,resource,hashlib
B=Path('/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware');L=Path('/home/anyelo/hg1-runtime-recovery-20261116');E=Path('/mnt/e/ONT/hg1-runtime-recovery-20261116')
resource.setrlimit(resource.RLIMIT_CORE,(0,0))
sys.path.insert(0,str(B/'tools/tenda-hg1'))
import qemu_control as q
kernel=Path('/home/anyelo/hg1-qc-vlan-build2/linux/vmlinux')
assert hashlib.sha256(kernel.read_bytes()).hexdigest()=='0d49f42284ea655fa08395db9f6a59812b53c4f33b2f4bce41e6c2f9a5af8f5f'
checks=[]
class RecoveryVM(q.VM):
 def __init__(self,*args,**kwargs):
  port=kwargs['http_port']
  kwargs['network']=['-drive','file='+str(L/'synthetic-factory.jffs2')+',if=none,format=raw,readonly=on,id=factory','-device','virtio-blk-pci,drive=factory','-netdev','user,id=lan,restrict=on,net=192.168.1.0/24,hostfwd=tcp:127.0.0.1:%d-192.168.1.12:443'%port,'-device','virtio-net-pci,netdev=lan,mac=52:54:00:12:34:01,romfile=']
  super().__init__(*args,**kwargs)
 def boot(self,*args,**kwargs):
  super().boot(*args,**kwargs)
  detected=False
  try:self.run('set -e; test 1 = 2; :')
  except RuntimeError as error:
   if not str(error).startswith('Guest command failed (1):'):raise
   detected=True
  assert detected
  self.run('set -e; ulimit -c 0; . /lib/functions/onu-software-version.sh; test ! -e /etc/build-id; test "$(onu_software_version)" = OWRT-17e9e83; test "$(apk query --installed --fields version --format json gpon-provision | jsonfilter -e \'@[0].version\')" = 1-r13')
  self.run('set -e; rtk_factory -p /dev/vdc hg1_optics_replay >/tmp/optical-replay.json; test "$(jsonfilter -i /tmp/optical-replay.json -e \'@.error\')" = 0; test "$(jsonfilter -i /tmp/optical-replay.json -e \'@.simulated\')" = true; test "$(jsonfilter -i /tmp/optical-replay.json -e \'@.hardware_access\')" = false; test "$(jsonfilter -i /tmp/optical-replay.json -e \'@.cold_configured\')" = true; test "$(jsonfilter -i /tmp/optical-replay.json -e \'@.post_cold_configured\')" = true; rm /tmp/optical-replay.json')
  self.run('set -e; for i in $(seq 1 100); do ubus list hg1 2>/dev/null | grep -qx hg1 && break; sleep 1; done; result=$(ubus -S call hg1 optical_recover); printf \'%s\\n\' "$result"; test "$(printf \'%s\' "$result" | jsonfilter -e \'@.ok\')" = false; apk query --installed --fields version --format json luci-app-hg1; test "$(apk query --installed --fields version --format json luci-app-hg1 | jsonfilter -e \'@[0].version\')" = 13', timeout=130)
  self.run('set -e; p=/sys/module/printk/parameters/time; old=$(stat -c %a "$p"); chmod 600 "$p"; test "$(stat -c %a "$p")" = 600; chmod "$old" "$p"; test "$(stat -c %a "$p")" = "$old"', timeout=130)
  self.run('set -e; eval "$(sed -n \'/^hg1_config_fingerprint() {/,/^hg1_config_matches() {/p\' /etc/init.d/gpon_provision | sed \'$d\')"; before=$(hg1_config_fingerprint); uci set gpon.optical.recovery=manual; manual=$(hg1_config_fingerprint); uci set gpon.optical.recovery=automatic; automatic=$(hg1_config_fingerprint); test "$manual" = "$automatic"; uci set gpon.identity.sn=TEST89ABCDEF; changed=$(hg1_config_fingerprint); test "$changed" != "$automatic"; uci revert gpon.optical.recovery; uci revert gpon.identity.sn; test "$(hg1_config_fingerprint)" = "$before"', timeout=130)
  checks.append({'failure_detection':True,'automatic_version':'OWRT-17e9e83','installed_package':'1-r13','packaged_mips_cli_synthetic_optical_replay':True,'no_real_factory_data':True,'installed_luci':'13','real_rpc_unsupported_board_refused':True,'module_parameter_root_chmod_and_restore':True,'actual_uci_canonical_fingerprint':True})
q.VM=RecoveryVM
try:q.smoke(kernel,Path('/home/anyelo/hg1-work-cache/runtime-recovery-qemu-20261116'))
finally:(E/'rootfs-runtime-checks.json').write_text(json.dumps({'checks':checks,'scope':'Exact new SquashFS on separate Malta kernel. Installed version helper, package version and actual packaged MIPS rtk_factory replay execute after each boot. A readonly extra disk contains only synthetic JFFS2 parameters; no HG1 kernel or GPON hardware emulation.'},indent=2)+'\n')
