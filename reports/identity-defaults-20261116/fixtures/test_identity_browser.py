from pathlib import Path
import os,sys,socket,subprocess,json,resource,time,shutil
resource.setrlimit(resource.RLIMIT_CORE,(0,0))
B=Path('/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware');L=Path('/home/anyelo/hg1-kernel-shutdown-20261116');E=Path('/mnt/e/ONT/hg1-identity-defaults-20261116');W=Path('/home/anyelo/hg1-work-cache/identity-ui-r4-20261116')
sys.path.insert(0,str(B/'tools/tenda-hg1'));from qemu_control import VM,inputs,save
kernel=Path('/home/anyelo/hg1-qc-vlan-build2/linux/vmlinux')
rootfs,overlay,report=inputs(kernel,W,E/'ui14-build/unsigned-rootfs.bin')
(W/'tmp').mkdir()
with socket.socket() as s:s.bind(('127.0.0.1',0));port=s.getsockname()[1]
vm=proc=None
try:
 vm=VM(kernel,rootfs,W/'boot',overlay,http_port=port);vm.boot()
 vm.run("set -e; for i in $(seq 1 100); do ubus list hg1 2>/dev/null | grep -qx hg1 && pidof uhttpd >/dev/null && break; sleep 1; done; uci set gpon.identity.source=manual; uci set gpon.identity.hw_ver=USER-HW; uci commit gpon; test \"$(apk query --installed --fields version --format json luci-app-hg1 | jsonfilter -e '@[0].version')\" = 14",timeout=140)
 tool=json.loads(Path('/mnt/e/ONT/hg1-runtime-recovery-20261116/browser-toolchain.json').read_text())
 env=dict(os.environ,HG1_PLAYWRIGHT_MODULE=tool['package_dir'],HG1_BROWSER='/home/anyelo/hg1-work-cache/recovery-browser-20261116/browsers/chromium_headless_shell-1194/chrome-linux/headless_shell',HG1_LUCI_URL='https://127.0.0.1:'+str(port),HG1_LUCI_OUTPUT=str(W),TMPDIR=str(W/'tmp'))
 with (W/'browser.log').open('wb') as log:
  proc=subprocess.Popen([tool['node'],str(L/'identity_browser.js')],env=env,stdout=log,stderr=subprocess.STDOUT)
  deadline=time.monotonic()+480
  while proc.poll() is None:
   vm.read()
   if time.monotonic()>deadline:raise RuntimeError('Browser deadline; inspect existing process')
 report['browser']=json.loads((W/'browser.json').read_text());assert proc.returncode==0 and report['browser']['status']=='PASS'
 verify="set -e; test \"$(uci get gpon.identity.hw_ver)\" = USER-HW; test \"$(uci get gpon.identity.product_code)\" = 7; test -z \"$(uci -q get gpon.identity.sn)\"; test -z \"$(uci -q get gpon.identity.sw_ver1)\"; test -z \"$(uci -q changes)\"; sync"
 vm.run(verify)
 vm.reboot_to_exit();vm.close();vm=None
 vm=VM(kernel,rootfs,W/'reboot',overlay,http_port=port);vm.boot();vm.run(verify)
 report['explicit_override_persists_after_reboot_without_materializing_placeholders']=True
 report['status']='PASS'
except BaseException as error:
 report['status']='FAIL';report['error']=str(error);raise
finally:
 if proc and proc.poll() is None:proc.terminate();proc.wait(timeout=10)
 if vm:vm.close()
 save(W/'qemu-ui.json',report)
 (E/'browser-r4').mkdir(exist_ok=True)
 for name in ['browser.json','browser.log','qemu-ui.json','identity-defaults-synthetic.png']:
  if (W/name).exists():shutil.copyfile(W/name,E/'browser-r4'/name)
print(json.dumps({'status':report.get('status'),'checks':len(report.get('browser',{}).get('checks',[]))}))
