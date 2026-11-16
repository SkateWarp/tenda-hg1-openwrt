from pathlib import Path
import subprocess, json, shutil, hashlib, sys, datetime
B=Path('/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware')
L=Path('/home/anyelo/hg1-runtime-recovery-20261116')
E=Path('/mnt/e/ONT/hg1-runtime-recovery-20261116')
R=Path('/home/anyelo/tenda-hg1-port')
C=Path('/home/anyelo/hg1-work-cache/runtime-recovery-fix-20261116')
def read(p): return json.loads(p.read_text())
def digest(p): return hashlib.sha256(p.read_bytes()).hexdigest()
def save(n, value): (E/n).write_text(json.dumps(value,indent=2)+'\n')
assert read(E/'build-job.json') == dict(read(E/'build-job.json'),status='TERMINAL',exit_code=0)
assert read(B/'artifacts/hg1/recheck-summary.json')['status']=='PASS'
dest=E/'candidate-artifacts'; assert not dest.exists(); shutil.copytree(B/'artifacts/hg1', dest)
m=read(dest/'build-manifest.json'); assert m['status']=='PASS'
for v in m['artifacts'].values():
    if isinstance(v,dict) and 'sha256' in v: assert digest(dest/v['path'])==v['sha256']
sys.path.insert(0,str(B/'tools/tenda-hg1')); import build
mismatches=build.matching_records(m['sources'],C); assert not mismatches, mismatches
manifest=read(R/'source-manifest.json')
for v in manifest['files']:
    p=C/v['path']; assert digest(p)==v['sha256'] and p.stat().st_mode&0o777==v['mode'],v['path']
save('reconstruction.json',{'status':'PASS','source_commit':read(L/'source-state.json')['source_commit'],
    'cache':str(C),'cache_backing_image':'/mnt/e/ONT/hg1-work-cache.ext4',
    'build_source_records':len(m['sources']),'export_files':len(manifest['files']),
    'removed_files':len(manifest['removed']),'patch_groups':len(manifest['patches']),
    'independent_binary_rebuild':False,'mismatches':mismatches})
elf=B/'build_dir/target-mips_mips32_musl/linux-realtek-luna_taroko/linux-6.18.63/vmlinux'
tool=B/'staging_dir/toolchain-mips_mips32_gcc-14.3.0_musl/bin/mips-openwrt-linux-musl-'
nm=subprocess.check_output([str(tool)+'nm','-S',str(elf)],text=True)
names=['hg1_optics_recover_locked','hg1_optics_recovery_allowed_locked','hg1_optics_set','hg1_recovery']
selected=[s for s in nm.splitlines() if s.split()[-1] in names]
assert {s.split()[-1] for s in selected}==set(names)
asm=(E/'linked-optical-recovery.asm').read_text()
required=['request_firmware_direct','hg1_seq_startup_validate','memcmp','hg1_optics_stop_locked',
    'hg1_optics_inhibited','luna_upstream_closed','hg1_optics_read_tx_locked','luna_data_retire',
    'luna_omci_identity_reset.constprop.0','gpon_ploam_set_sn','hg1_optics_start_attempt_locked']
for name in required: assert '<'+name+'>' in asm,name
save('linked-kernel-check.json',{'status':'PASS','vmlinux_sha256':digest(elf),
    'symbols':selected,'recovery_calls_present':required,
    'disassembly_sha256':digest(E/'linked-optical-recovery.asm'),
    'scope':'Actual linked HG1 ELF and matching staged source. No physical execution or PON drain proof.'})
all_hist=[json.loads(s) for s in (E/'space-build-history.jsonl').read_text().splitlines()]
start=datetime.datetime.fromisoformat(m['build_id'])-datetime.timedelta(seconds=5)
hist=[v for v in all_hist if datetime.datetime.fromisoformat(v['report']['checked_at_utc'])>=start]
backing=[f['available_bytes'] for v in hist for f in v['report']['filesystems'] if f.get('windows_drive')=='C']
assert backing and all(v['exit_code']==0 for v in hist)
save('storage-summary.json',{'status':'PASS','build_space_checks':len(hist),'minimum_free_gib':8,
    'check_interval_seconds':20,'minimum_backing_drive_free_bytes_during_build':min(backing),
    'cache_image':'/mnt/e/ONT/hg1-work-cache.ext4','source_cache':str(C),
    'scope':'Active build stays C-backed and is monitored. Source reconstruction, browser and VM workspaces use verified E-backed ext4. SDK and backups retained.'})
save('post-checks.json',{'status':'PASS','at_utc':datetime.datetime.now(datetime.timezone.utc).isoformat()})
print(json.dumps(read(E/'reconstruction.json'),indent=2))
