from pathlib import Path
import subprocess,json,shutil,datetime,resource,os
resource.setrlimit(resource.RLIMIT_CORE,(0,0))
B=Path('/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware');R=Path('/home/anyelo/tenda-hg1-port');L=Path('/home/anyelo/hg1-nic-reset-scope-20261116');E=Path('/mnt/e/ONT/hg1-nic-reset-scope-20261116');Q=Path('/home/anyelo/hg1-work-cache/nic-reset-qemu-20261116');state=E/'qualification-job.json'
def read(p):return json.loads(p.read_text())
def record(status,**fields):state.write_text(json.dumps({'status':status,'pid':os.getpid(),'at_utc':datetime.datetime.now(datetime.timezone.utc).isoformat(),**fields},indent=2)+'\n')
assert read(E/'qualification-qemu-drvfs-rejection.json')['status']=='FAIL'
assert 'Operation not supported' in (E/'qemu-control/boot-1/qemu.log').read_text()
assert not Q.exists()
mount=json.loads(subprocess.check_output(['python3','-s',str(R/'tools/wsl_cache.py'),'status','--image','/mnt/e/ONT/hg1-work-cache.ext4','--mountpoint','/home/anyelo/hg1-work-cache'],text=True))
assert mount['status']=='MOUNTED' and mount['filesystem']=='ext4'
(E/'qemu-workspace-mount.json').write_text(json.dumps(mount,indent=2)+'\n')
m=read(E/'candidate-artifacts/build-manifest.json');feed=read(E/'signed-apks/package-feed.json')
assert m['status']==feed['status']=='PASS' and feed['rootfs']['sha256']==m['artifacts']['rootfs']['sha256']
record('RUNNING',phase='exact_new_rootfs_qemu_on_e_backed_ext4')
try:
 with (E/'qemu-control-final.log').open('wb') as f:subprocess.run(['python3','-s',str(L/'verify_new_rootfs.py')],cwd=B,stdout=f,stderr=subprocess.STDOUT,check=True)
 q=read(Q/'qemu-control.json');runtime=read(E/'rootfs-runtime-checks.json')
 assert q['status']=='PASS' and q['rootfs']['sha256']==m['artifacts']['rootfs']['sha256']
 assert len(runtime['checks'])==2 and all(c['failure_detection'] and c['packaged_mips_cli_synthetic_optical_replay'] for c in runtime['checks'])
 shutil.copyfile(Q/'qemu-control.json',E/'qemu-control.json')
 qscope={'status':'NEW_EXACT_ROOTFS_QEMU_PASS','rootfs_sha256':m['artifacts']['rootfs']['sha256'],'rerun_this_milestone':True,'workspace':str(Q),'backing_image':'/mnt/e/ONT/hg1-work-cache.ext4','initial_host_failure':'Direct Windows E (DrvFS) does not support the Unix serial socket. The VM exited before guest boot. Recovered by using the already verified E-backed ext4 mount; source/image bytes unchanged.','scope':'Exact new rootfs and strict installed MIPS CLI checks on a separate pinned Malta kernel, not the new HG1 kernel or GPON ASIC.'}
 (E/'qemu-qualification-scope.json').write_text(json.dumps(qscope,indent=2)+'\n')
 hist=[json.loads(line) for line in (E/'space-build-history.jsonl').read_text().splitlines()]
 backing=[f['available_bytes'] for r in hist for f in r['report']['filesystems'] if f.get('windows_drive')=='C'];assert backing and all(r['exit_code']==0 for r in hist)
 subprocess.run(['python3','-s',str(R/'tools/check_host_space.py'),str(B),'--wsl-host-drive','C','--output',str(E/'space-after-build.json')],check=True,stdout=subprocess.DEVNULL)
 (E/'storage-summary.json').write_text(json.dumps({'status':'PASS','build_space_checks':len(hist),'minimum_free_gib':8,'check_interval_seconds':20,'minimum_backing_drive_free_bytes_during_build':min(backing),'latest':read(E/'space-after-build.json'),'cache_image':'/mnt/e/ONT/hg1-work-cache.ext4','source_cache':'/home/anyelo/hg1-work-cache/nic-reset-scope-20261116','qemu_workspace':str(Q),'scope':'Active build remains on the C-backed distro; independent reconstruction and QEMU workspace use verified E-backed ext4. No SDK, backup or distribution files removed.'},indent=2)+'\n')
 record('PASS',kernel_sha256=m['artifacts']['kernel']['sha256'],rootfs_sha256=m['artifacts']['rootfs']['sha256'],qemu_scope=qscope['status'])
except BaseException as error:record('FAIL',error=str(error));raise
print(state.read_text())
