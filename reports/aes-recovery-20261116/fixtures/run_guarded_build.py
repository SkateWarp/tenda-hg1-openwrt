"""Run one local build after verifying the E-backed cache and both reserves."""
from pathlib import Path
import argparse, subprocess, json, os, time, signal, resource, datetime

resource.setrlimit(resource.RLIMIT_CORE,(0,0))
R=Path('/home/anyelo/tenda-hg1-port')
B=Path('/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware')
mount=Path('/home/anyelo/hg1-work-cache')
image=Path('/mnt/e/ONT/hg1-work-cache.ext4')
build_cache=B/'build_dir/target-mips_mips32_musl/linux-realtek-luna_taroko'
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--report-dir',type=Path,required=True)
p.add_argument('--check-only',action='store_true')
p.add_argument('--jobs',type=int,default=8)
a=p.parse_args();out=a.report_dir.resolve();out.mkdir(parents=True,exist_ok=False)
def record(**fields):
 (out/'job.json').write_text(json.dumps(dict(at_utc=datetime.datetime.now(datetime.timezone.utc).isoformat(),**fields),indent=2)+'\n')
def space_ok():
 status=subprocess.run(['python3','-s',str(R/'tools/wsl_cache.py'),'status','--image',str(image),
     '--mountpoint',str(mount)],capture_output=True,text=True,timeout=25)
 if status.returncode:return False
 data=json.loads(status.stdout)
 if data['status']!='MOUNTED' or data.get('filesystem')!='ext4':return False
 if not build_cache.is_symlink() or mount not in build_cache.resolve().parents:return False
 for label,path,drive in [('source-and-C',B,'C'),('build-cache-and-E',build_cache,'E')]:
  r=subprocess.run(['python3','-s',str(R/'tools/check_host_space.py'),str(path),
       '--minimum-gib','8','--wsl-host-drive',drive,'--output',str(out/(label+'.json'))],
       capture_output=True,text=True,timeout=25)
  with (out/'space-history.jsonl').open('a') as f:
   f.write(json.dumps({'check':label,'exit_code':r.returncode,'report':json.loads(r.stdout)})+'\n')
  if r.returncode:return False
 return True
record(status='CHECKING_SPACE')
if not space_ok():record(status='SPACE_OR_MOUNT_CHECK_FAILED');raise SystemExit(1)
if a.check_only:record(status='PASS_CHECK_ONLY',build_started=False);raise SystemExit(0)
record(status='RUNNING',worker_pid=os.getpid(),check_interval_seconds=20,minimum_free_gib=8)
aborted=False
with (out/'build-driver.log').open('wb') as log:
 proc=subprocess.Popen(['python3','-s','tools/tenda-hg1/build.py','build','--jobs',str(a.jobs)],
     cwd=B,stdout=log,stderr=subprocess.STDOUT,start_new_session=True)
 while proc.poll() is None:
  try:proc.wait(timeout=20)
  except subprocess.TimeoutExpired:
   try:ok=space_ok()
   except Exception:ok=False
   if not ok:
    aborted=True;os.killpg(proc.pid,signal.SIGTERM)
    try:proc.wait(timeout=15)
    except subprocess.TimeoutExpired:os.killpg(proc.pid,signal.SIGKILL);proc.wait()
    break
record(status='ABORTED_SPACE_GUARD' if aborted else 'TERMINAL',exit_code=proc.returncode)
raise SystemExit(1 if aborted else proc.returncode)
