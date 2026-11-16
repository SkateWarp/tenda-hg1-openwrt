from pathlib import Path
import subprocess, json, shutil, hashlib, sys, datetime
B=Path('/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware')
L=Path('/home/anyelo/hg1-aes-offload-fence-20261116')
E=Path('/mnt/e/ONT/hg1-aes-offload-fence-20261116')
R=Path('/home/anyelo/tenda-hg1-port')
C=Path('/home/anyelo/hg1-work-cache/aes-offload-20261116')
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
names=['l34_lookup_set','rtl9602c_l34_inhibit','rtl9602c_offload_block_atomic',
    'rtl9602c_offload_ops','luna_op_aes_arm_switch','luna_op_aes_cancel_switch','luna_op_aes_stage_key']
selected=[line for line in nm.splitlines() if line.split()[-1] in names]
assert {line.split()[-1] for line in selected}==set(names)
by_name={line.split()[-1]:(int(line.split()[0],16),int(line.split()[1],16)) for line in selected}
# The exact compiled ops object must point to the new callback, not merely
# contain an unused implementation elsewhere in the linked image.
import struct
raw=elf.read_bytes();assert raw[:6]==b'\x7fELF\x01\x02'
shoff=struct.unpack_from('>I',raw,32)[0];entsize,count=struct.unpack_from('>HH',raw,46)
addr,size=by_name['rtl9602c_offload_ops'];assert size==12
object_bytes=None
for i in range(count):
    section=struct.unpack_from('>10I',raw,shoff+i*entsize)
    address,offset,length=section[3],section[4],section[5]
    if address<=addr and addr+size<=address+length:
        object_bytes=raw[offset+addr-address:offset+addr-address+size];break
assert object_bytes is not None
pointers=struct.unpack('>III',object_bytes)
assert pointers[2]==by_name['rtl9602c_offload_block_atomic'][0]
engine_name=next(line.split()[-1] for line in nm.splitlines() if line.split()[-1].startswith('l34_engine_on.'))
engine_asm=subprocess.check_output([str(tool)+'objdump','-d','--disassemble='+engine_name,str(elf)])
assert b'<l34_lookup_set>' in engine_asm
(E/'linked-l34-engine-enable.asm').write_bytes(engine_asm)
block=(E/'linked-rtl9602c_offload_block_atomic.asm').read_bytes()
assert b'<rtl9602c_l34_inhibit>' in block and b'<queue_work_on>' in block
save('linked-kernel-check.json',{'status':'PASS','vmlinux_sha256':digest(elf),
    'symbols':selected,'ops_object_hex':object_bytes.hex(),
    'compiled_block_callback_pointer':hex(pointers[2]),
    'engine_enable_function':engine_name,'engine_enable_uses_locked_gate':True,
    'atomic_callback_uses_inhibit_and_queues_work':True,
    'scope':'Actual linked HG1 ELF, ops object and staged source. IRQ-exclusion and indirect MMIO are compiled, not physically executed. No active AES bank or pipeline-drain certificate.'})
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
