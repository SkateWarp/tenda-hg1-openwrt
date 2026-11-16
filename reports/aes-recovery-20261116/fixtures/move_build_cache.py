from pathlib import Path
import os, stat, subprocess, json, hashlib, shutil, datetime
B=Path('/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware')
E=Path('/mnt/e/ONT/hg1-aes-rekey-recovery-20261116')
root=Path('/home/anyelo/hg1-work-cache')
source=B/'build_dir/target-mips_mips32_musl/linux-realtek-luna_taroko'
target=root/'hg1-active-build-20261116'
backup=source.with_name(source.name+'.before-e-cache-20261116')
def write(name,data):(E/name).write_text(json.dumps(data,indent=2)+'\n')
def digest(p):
 h=hashlib.sha256()
 with p.open('rb') as f:
  for block in iter(lambda:f.read(1024*1024),b''):h.update(block)
 return h.hexdigest()
def inventory(base):
 rows=[]
 for directory,dirs,files in os.walk(base,followlinks=False):
  for name in sorted(dirs+files):
   p=Path(directory)/name;s=p.lstat();row={'path':p.relative_to(base).as_posix(),'mode':stat.S_IMODE(s.st_mode)}
   if stat.S_ISLNK(s.st_mode):row.update(type='symlink',target=os.readlink(p))
   elif stat.S_ISREG(s.st_mode):row.update(type='file',bytes=s.st_size,sha256=digest(p))
   elif stat.S_ISDIR(s.st_mode):row.update(type='directory')
   else:raise RuntimeError('Unexpected special file: '+str(p))
   rows.append(row)
 return sorted(rows,key=lambda v:v['path'])
assert json.loads((E/'build-job.json').read_text())['status']=='TERMINAL'
assert json.loads((E/'build-job.json').read_text())['exit_code']==0
assert not source.is_symlink() and source.is_dir() and not target.exists() and not backup.exists()
mount=subprocess.check_output(['findmnt','-n','-o','FSTYPE,SOURCE','--target',str(root)],text=True).split()
assert mount[0]=='ext4' and mount[1].startswith('/dev/loop')
loop=json.loads(subprocess.check_output(['losetup','--list','--json','--output','NAME,BACK-FILE',mount[1]],text=True))['loopdevices'][0]
assert Path(loop['back-file']).resolve()==Path('/mnt/e/ONT/hg1-work-cache.ext4').resolve()
assert shutil.disk_usage(root).free>10*1024**3
write('build-cache-move-job.json',{'status':'COPYING','source':str(source),'target':str(target)})
subprocess.run(['cp','-a','--',str(source),str(target)],check=True)
write('build-cache-move-job.json',{'status':'COMPARING','source':str(source),'target':str(target)})
before=inventory(source);after=inventory(target);assert before==after
serialized=json.dumps(before,sort_keys=True,separators=(',',':')).encode()
(E/'build-cache-inventory.json').write_bytes(serialized+b'\n')
report={'status':'VERIFIED_COPY_ORIGINAL_RETAINED','source':str(source),'target':str(target),
 'backup':str(backup),'entries':len(before),'files':sum(v['type']=='file' for v in before),
 'file_bytes':sum(v.get('bytes',0) for v in before),'inventory_sha256':hashlib.sha256(serialized+b'\n').hexdigest(),
 'preserves_file_hashes_modes_and_symlink_targets':True,'backing_image':loop['back-file'],
 'at_utc':datetime.datetime.now(datetime.timezone.utc).isoformat()}
source.rename(backup);source.symlink_to(target,target_is_directory=True)
assert inventory(source)==before
write('build-cache-move.json',report)
write('build-cache-move-job.json',{'status':'LINKED_ORIGINAL_RETAINED'})
print(json.dumps(report,indent=2))
