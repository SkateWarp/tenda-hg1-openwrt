from pathlib import Path
import subprocess,json,shutil,datetime,sys,hashlib,resource,os
resource.setrlimit(resource.RLIMIT_CORE,(0,0))
B=Path('/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware')
L=Path('/home/anyelo/hg1-nic-reset-scope-20261116');E=Path('/mnt/e/ONT/hg1-nic-reset-scope-20261116')
R=Path('/home/anyelo/tenda-hg1-port');C=Path('/home/anyelo/hg1-work-cache/nic-reset-scope-20261116');state=E/'qualification-job.json'
def record(status,**fields):state.write_text(json.dumps(dict(status=status,pid=os.getpid(),at_utc=datetime.datetime.now(datetime.timezone.utc).isoformat(),**fields),indent=2)+'\n')
def read(p):return json.loads(p.read_text())
def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def logged(args,name,cwd=B):
 with (E/name).open('wb') as f:subprocess.run(args,cwd=cwd,stdout=f,stderr=subprocess.STDOUT,check=True)
assert read(E/'build-job.json')['status']=='TERMINAL' and read(E/'build-job.json')['exit_code']==0
record('RUNNING',phase='artifact_checks')
try:
 dest=E/'candidate-artifacts'
 if '--resume-after-symbol-audit' in sys.argv:
  assert dest.exists() and digest(dest/'build-manifest.json')==digest(B/'artifacts/hg1/build-manifest.json')
  assert read(B/'artifacts/hg1/recheck-summary.json')['status']=='PASS'
 else:
  logged(['python3','-s','tools/tenda-hg1/build.py','check'],'post-build-check.log')
  assert not dest.exists();shutil.copytree(B/'artifacts/hg1',dest)
 m=read(dest/'build-manifest.json');assert m['status']=='PASS'
 for entry in m['artifacts'].values():
  if isinstance(entry,dict) and 'sha256' in entry:assert digest(dest/entry['path'])==entry['sha256']
 record('RUNNING',phase='reconstruction_and_linked_kernel')
 sys.path.insert(0,str(B/'tools/tenda-hg1'));import build
 mismatches=build.matching_records(m['sources'],C);assert not mismatches,mismatches
 # Full port export modes/content are separate from build input identity.
 manifest=read(R/'source-manifest.json')
 for v in manifest['files']:
  p=C/v['path'];assert digest(p)==v['sha256'] and p.stat().st_mode&0o777==v['mode'],v['path']
 reconstruction={'status':'PASS','source_commit':read(L/'source-state.json')['source_commit'],'cache':str(C),'cache_backing_image':'/mnt/e/ONT/hg1-work-cache.ext4','build_source_records':len(m['sources']),'export_files':len(manifest['files']),'removed_files':len(manifest['removed']),'patch_groups':len(manifest['patches']),'mismatches':mismatches,'independent_binary_rebuild':False}
 (E/'reconstruction.json').write_text(json.dumps(reconstruction,indent=2)+'\n')
 elf=B/'build_dir/target-mips_mips32_musl/linux-realtek-luna_taroko/linux-6.18.63/vmlinux'
 tool=B/'staging_dir/toolchain-mips_mips32_gcc-14.3.0_musl/bin/mips-openwrt-linux-musl-'
 nm=subprocess.check_output([str(tool)+'nm','-S',str(elf)],text=True)
 names=['luna_gpon_nic_reset_begin','luna_gpon_nic_reset_abort','luna_gpon_nic_reset_end','luna_nic_reset_pending','rtl9602c_eth_open','rtl9602c_eth_recover_work']
 selected=[line for line in nm.splitlines() if line.split()[-1] in names]
 assert {line.split()[-1] for line in selected}==set(names),selected
 asm=subprocess.check_output([str(tool)+'objdump','-d','--disassemble=luna_gpon_nic_reset_abort',str(elf)])
 startup_asm=subprocess.check_output([str(tool)+'objdump','-d','--disassemble=rtl9602c_eth_open',str(elf)])
 for entry in ['luna_gpon_nic_reset_begin','luna_gpon_nic_reset_abort','luna_gpon_nic_reset_end']:
  assert ('<'+entry+'>').encode() in startup_asm,entry
 (E/'linked-mac-startup.asm').write_bytes(startup_asm)
 (E/'linked-reset-abort.asm').write_bytes(asm)
 (E/'linked-kernel-check.json').write_text(json.dumps({'status':'PASS','vmlinux_sha256':digest(elf),'symbols':selected,'startup_audit':'The compiler inlines rtl9602c_eth_hw_start into rtl9602c_eth_open; its actual disassembly references begin, abort and end. The initial standalone-helper symbol requirement was rejected as a verifier assumption, not a build failure.','startup_disassembly_sha256':hashlib.sha256(startup_asm).hexdigest(),'disassembly_sha256':hashlib.sha256(asm).hexdigest(),'scope':'Actual newly linked HG1 ELF and source/staging identity. No physical execution or PON drain proof.'},indent=2)+'\n')
 record('RUNNING',phase='signed_package_feed')
 logged(['python3','-s','tools/tenda-hg1/package_feed.py',str(E/'signed-apks')],'package-feed.log')
 feed=read(E/'signed-apks/package-feed.json');assert feed['status']=='PASS' and feed['rootfs']['sha256']==m['artifacts']['rootfs']['sha256']
 oldE=Path('/mnt/e/ONT/hg1-optical-gate-20261116');oldL=Path('/home/anyelo/hg1-optical-gate-20261116')
 old=read(oldE/'candidate-artifacts/build-manifest.json')
 if m['artifacts']['rootfs']['sha256']==old['artifacts']['rootfs']['sha256']:
  q=read(oldL/'qemu-control/qemu-control.json');runtime=read(oldE/'rootfs-runtime-checks.json')
  assert q['status']=='PASS' and q['rootfs']['sha256']==m['artifacts']['rootfs']['sha256']
  shutil.copyfile(oldL/'qemu-control/qemu-control.json',E/'qemu-control.json')
  shutil.copyfile(oldE/'rootfs-runtime-checks.json',E/'rootfs-runtime-checks.json')
  qscope={'status':'EXACT_ROOTFS_PRIOR_QUALIFICATION_REUSED','rootfs_sha256':m['artifacts']['rootfs']['sha256'],'previous_report':'../optical-gate-20261116/README.md','rerun_this_milestone':False,'scope':'Byte-identical rootfs. Reuse prior six QEMU control checks and two strict post-boot packaged MIPS synthetic replay checks. New HG1 kernel was not executed by the Malta VM.'}
 else:
  record('RUNNING',phase='exact_new_rootfs_qemu')
  for name in ['synthetic-factory.jffs2','synthetic-factory.json']:shutil.copyfile(oldL/name,L/name)
  logged(['python3','-s',str(L/'verify_new_rootfs.py')],'qemu-control.log')
  shutil.copyfile(E/'qemu-control/qemu-control.json',E/'qemu-control.json')
  qscope={'status':'NEW_EXACT_ROOTFS_QEMU_PASS','rootfs_sha256':m['artifacts']['rootfs']['sha256'],'rerun_this_milestone':True,'scope':'New exact rootfs on separate pinned Malta kernel, not the HG1 kernel or GPON ASIC.'}
 (E/'qemu-qualification-scope.json').write_text(json.dumps(qscope,indent=2)+'\n')
 hist=[json.loads(line) for line in (E/'space-build-history.jsonl').read_text().splitlines()]
 backing=[f['available_bytes'] for r in hist for f in r['report']['filesystems'] if f.get('windows_drive')=='C']
 assert backing and all(r['exit_code']==0 for r in hist)
 logged(['python3','-s',str(R/'tools/check_host_space.py'),str(B),'--wsl-host-drive','C','--output',str(E/'space-after-build.json')],'space-after-build.log')
 (E/'storage-summary.json').write_text(json.dumps({'status':'PASS','build_space_checks':len(hist),'minimum_free_gib':8,'check_interval_seconds':20,'minimum_backing_drive_free_bytes_during_build':min(backing),'latest':read(E/'space-after-build.json'),'cache_image':'/mnt/e/ONT/hg1-work-cache.ext4','source_cache':str(C),'scope':'Active build remains on the C-backed distro; independent reconstruction cache is on verified E-backed ext4. No unrelated SDK, backup or distribution files removed.'},indent=2)+'\n')
 record('PASS',kernel_sha256=m['artifacts']['kernel']['sha256'],rootfs_sha256=m['artifacts']['rootfs']['sha256'],qemu_scope=qscope['status'])
except BaseException as e:record('FAIL',error=str(e));raise
print(state.read_text())
