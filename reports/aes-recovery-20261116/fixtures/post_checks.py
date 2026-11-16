from pathlib import Path
import subprocess, json, shutil, hashlib, sys, datetime, struct, re
B=Path('/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware')
L=Path('/home/anyelo/hg1-aes-rekey-recovery-20261116')
E=Path('/mnt/e/ONT/hg1-aes-rekey-recovery-20261116')
R=Path('/home/anyelo/tenda-hg1-port')
C=Path('/home/anyelo/hg1-work-cache/aes-recovery-20261116')
def read(p):return json.loads(p.read_text())
def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(n,v):(E/n).write_text(json.dumps(v,indent=2)+'\n')
assert read(E/'build-job.json')['status']=='TERMINAL' and read(E/'build-job.json')['exit_code']==0
assert read(B/'artifacts/hg1/recheck-summary.json')['status']=='PASS'
dest=E/'candidate-artifacts'
if not dest.exists():shutil.copytree(B/'artifacts/hg1',dest)
else:assert read(dest/'build-manifest.json')['build_id']==read(B/'artifacts/hg1/build-manifest.json')['build_id']
m=read(dest/'build-manifest.json');assert m['status']=='PASS'
for v in m['artifacts'].values():
    if isinstance(v,dict) and 'sha256' in v:assert digest(dest/v['path'])==v['sha256']
sys.path.insert(0,str(B/'tools/tenda-hg1'));import build
mismatches=build.matching_records(m['sources'],C);assert not mismatches,mismatches
export=read(R/'source-manifest.json')
for v in export['files']:
    p=C/v['path'];assert digest(p)==v['sha256'] and p.stat().st_mode&0o777==v['mode'],v['path']
for p in export['removed']:assert not (C/p).exists()
save('reconstruction.json',{'status':'PASS','source_commit':read(L/'source-state.json')['source_commit'],
    'cache':str(C),'cache_backing_image':'/mnt/e/ONT/hg1-work-cache.ext4',
    'build_source_records':len(m['sources']),'export_files':len(export['files']),
    'removed_files':len(export['removed']),'patch_groups':len(export['patches']),
    'independent_binary_rebuild':False,'mismatches':mismatches})
elf=B/'build_dir/target-mips_mips32_musl/linux-realtek-luna_taroko/linux-6.18.63/vmlinux'
tool=B/'staging_dir/toolchain-mips_mips32_gcc-14.3.0_musl/bin/mips-openwrt-linux-musl-'
nm=subprocess.check_output([str(tool)+'nm','-S',str(elf)],text=True)
names=['gpon_ploam_key_uncertain','gpon_ploam_poll_keys','luna_op_aes_arm_switch',
       'luna_ploam_ops','luna_aes_recovery_hold','luna_aes_arm_valid','luna_aes_key_fresh']
selected=[s for s in nm.splitlines() if s.split()[-1] in names]
assert {s.split()[-1] for s in selected}==set(names)
symbols={s.split()[-1]:(int(s.split()[0],16),int(s.split()[1],16)) for s in selected}
raw=elf.read_bytes();assert raw[:6]==b'\x7fELF\x01\x02'
shoff=struct.unpack_from('>I',raw,32)[0];entsize,count=struct.unpack_from('>HH',raw,46)
def object_bytes(name):
    addr,size=symbols[name]
    for i in range(count):
        section=struct.unpack_from('>10I',raw,shoff+i*entsize)
        address,offset,length=section[3],section[4],section[5]
        if address<=addr and addr+size<=address+length:
            return raw[offset+addr-address:offset+addr-address+size]
    raise AssertionError(name)
h=(C/'target/linux/gpon-common/files-6.18/drivers/net/gpon/gpon_ploam.h').read_text()
start=h.index('struct gpon_ploam_ops {');block=h[start:h.index('\n};',start)]
fields=re.findall(r'\(\*(\w+)\)\(',block)
assert re.search(r'gpon_unsup_fn\s+unsupported;',block)
fields.append('unsupported')  # final diagnostic callback uses a pointer typedef
obj=object_bytes('luna_ploam_ops');assert len(obj)==len(fields)*4
offset=fields.index('aes_arm_switch')*4
callback=struct.unpack_from('>I',obj,offset)[0]
assert callback==symbols['luna_op_aes_arm_switch'][0]
for name in ['luna_op_aes_arm_switch','gpon_ploam_key_uncertain','gpon_ploam_poll_keys']:
    asm=subprocess.check_output([str(tool)+'objdump','-d','--disassemble='+name,str(elf)])
    (E/('linked-'+name+'.asm')).write_bytes(asm)
shim=(E/'linked-luna_op_aes_arm_switch.asm').read_bytes()
assert b'<gpon_ploam_key_uncertain>' in shim and b'<gpon_ploam_poll_keys>' in shim
save('linked-kernel-check.json',{'status':'PASS','vmlinux_sha256':digest(elf),'symbols':selected,
    'ops_object_size':len(obj),'ops_callback_offset':offset,'compiled_arm_callback_pointer':hex(callback),
    'arm_callback_calls_typed_recovery_and_common_poll':True,
    'scope':'Actual linked big-endian HG1 ELF and staged production source. No hardware AES execution, active-bank certificate or physical drain observation.'})
history=[json.loads(s) for s in (E/'space-build-history.jsonl').read_text().splitlines()]
backing=[f['available_bytes'] for v in history for f in v['report']['filesystems'] if f.get('windows_drive')=='C']
assert backing and all(v['exit_code']==0 for v in history)
save('storage-summary.json',{'status':'PASS','build_space_checks':len(history),'minimum_free_gib':8,
    'check_interval_seconds':20,'minimum_backing_drive_free_bytes_during_build':min(backing),
    'cache_image':'/mnt/e/ONT/hg1-work-cache.ext4','source_cache':str(C),
    'trim_pause':read(E/'build-space-pause.json'),
    'scope':'C-backed active build guarded and briefly stopped for online trim of already free blocks. The trim return is not a claim of equal Windows space reclaimed. Reconstruction and VM workspaces use verified E-backed ext4. SDK and unit backups retained.'})
save('post-checks.json',{'status':'PASS','at_utc':datetime.datetime.now(datetime.timezone.utc).isoformat()})
print(json.dumps(read(E/'reconstruction.json'),indent=2))
