from pathlib import Path
import subprocess,json,datetime,os,time,signal,resource
b=Path('/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware')
e=Path('/mnt/e/ONT/hg1-aes-rekey-recovery-20261116');state=e/'build-job.json'
resource.setrlimit(resource.RLIMIT_CORE,(0,0))
def record(**fields):state.write_text(json.dumps(dict(time_utc=datetime.datetime.now(datetime.timezone.utc).isoformat(),**fields),indent=2)+'\n')
def enough_space():
 p=subprocess.run(['python3','-s','/home/anyelo/tenda-hg1-port/tools/check_host_space.py',str(b),'--wsl-host-drive','C','--minimum-gib','8','--output',str(e/'space-build-latest.json')],capture_output=True,timeout=25)
 with (e/'space-build-history.jsonl').open('ab') as f:
  f.write(json.dumps({'exit_code':p.returncode,'report':json.loads(p.stdout)}).encode()+b'\n')
 return p.returncode==0
record(status='CHECKING_SPACE',worker_pid=os.getpid())
if not enough_space():record(status='SPACE_CHECK_FAILED');raise SystemExit(1)
record(status='RUNNING',worker_pid=os.getpid(),space_check_interval_seconds=20,minimum_free_gib=8)
aborted=False
with (e/'build-driver.log').open('wb') as f:
 proc=subprocess.Popen(['python3','-s','tools/tenda-hg1/build.py','build','--jobs','8'],cwd=b,stdout=f,stderr=subprocess.STDOUT,start_new_session=True)
 while proc.poll() is None:
  try:proc.wait(timeout=20)
  except subprocess.TimeoutExpired:
   try:ok=enough_space()
   except Exception:ok=False
   if not ok:
    aborted=True;os.killpg(proc.pid,signal.SIGTERM)
    try:proc.wait(timeout=15)
    except subprocess.TimeoutExpired:os.killpg(proc.pid,signal.SIGKILL);proc.wait()
    break
record(status='ABORTED_SPACE_GUARD' if aborted else 'TERMINAL',exit_code=proc.returncode)
print(state.read_text())
raise SystemExit(1 if aborted else proc.returncode)
