from pathlib import Path
import sys, subprocess, resource, json, hashlib, re
resource.setrlimit(resource.RLIMIT_CORE,(0,0))
B=Path('/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware')
L=Path('/home/anyelo/hg1-aes-offload-fence-20261116');E=Path('/mnt/e/ONT/hg1-aes-offload-fence-20261116')
ETH=B/'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek'
sys.path.insert(0,str(B/'tools/tenda-hg1'))
import test_offload_retire as offload
import test_aes_key_lifecycle as aes
from test_tx_lifetime import function
records=[];original_run=subprocess.run
class Finished(BaseException):pass

previous=json.loads(Path('/mnt/e/ONT/hg1-runtime-recovery-20261116/candidate-artifacts/build-manifest.json').read_text())
for name in ['rtl9602c_l34.c','luna_aes.inc']:
    expected=next(v['sha256'] for v in previous['sources'] if v['path'].endswith('/'+name))
    assert hashlib.sha256((L/'baseline'/name).read_bytes()).hexdigest()==expected

def run_offload(tmp,filename,extra_flags=()):
    assert filename=='offload_retire_test.c' and not extra_flags
    text=(B/'tools/tenda-hg1'/filename).read_text()
    old='assert(l == &ep.l34 && (off == L34_GLB_CFG ? lookup_depth : table_depth)); register_writes++;'
    assert text.count(old)==1
    # Permit the old unlocked writer so the counterexample is the actual
    # re-enable behavior, rather than merely our new lock assertion.
    text=text.replace(old,'assert(l == &ep.l34 && (table_depth || (off == L34_GLB_CFG && lookup_depth))); register_writes++;')
    c=tmp/'offload-counter.c';c.write_text(text)
    inc=tmp/'offload_engine.inc';current=inc.read_text()
    old_function=function((L/'baseline/rtl9602c_l34.c').read_text(),'l34_engine_on')
    new_function=function(current,'l34_engine_on')
    for label,body,expect_failure in [('positive',current,False),('predecessor',current.replace(new_function,old_function),True)]:
        inc.write_text(body);binary=tmp/('counter-'+label)
        flags=['cc','-no-pie','-fsanitize=address,undefined','-pthread','-std=gnu11','-O1','-g',
            '-Wall','-Wextra','-Werror','-ffunction-sections','-fdata-sections','-Wl,--gc-sections',
            '-I'+str(tmp),'-I'+str(ETH),str(c),'-o',str(binary)]
        original_run(flags,check=True,capture_output=True)
        result=original_run([str(binary)],capture_output=True,timeout=45)
        (E/('enable-race-'+label+'.log')).write_bytes(result.stdout+result.stderr)
        if expect_failure:
            assert result.returncode==-6 and b'l34_engine_on(&ep.l34)==-EAGAIN' in result.stderr
            records.append({'case':'Enable after inhibition in the reset-wait window','status':'OLD_FUNCTION_BEHAVIORAL_FAILURE_REPRODUCED','returncode':result.returncode,'old_function_sha256':hashlib.sha256(old_function.encode()).hexdigest(),'positive_control':'same relaxed MMIO boundary with corrected production function passes'})
        else:assert result.returncode==0
    raise Finished()

case=offload.OffloadRetirementTests();case.run_component=run_offload
try:case.test_ownership_gate_and_pending_install()
except Finished:pass
assert len(records)==1

def traced_run(args,**kwargs):
    if args[0]=='cc':
        tmp=Path(args[args.index('-o')+1]).parent
        current=(ETH/'luna_aes.inc').read_text()
        old=function((L/'baseline/luna_aes.inc').read_text(),'gpon_aes_cancel_switch')
        new=function(current,'gpon_aes_cancel_switch')
        assert old!=new
        (tmp/'luna_aes.inc').write_text(current.replace(new,old))
        return original_run(args,**kwargs)
    if len(args)==1 and Path(args[0]).name=='host':
        result=original_run(args,capture_output=True,timeout=45)
        (E/'cancel-gate-predecessor.log').write_bytes(result.stdout+result.stderr)
        assert result.returncode==-6 and b'gpon_aes_cancel_switch()==errors[i] && writes==before' in result.stderr
        old=function((L/'baseline/luna_aes.inc').read_text(),'gpon_aes_cancel_switch')
        records.append({'case':'Comparator mutation despite refused independent producer gate','status':'OLD_FUNCTION_BEHAVIORAL_FAILURE_REPRODUCED','returncode':result.returncode,'old_function_sha256':hashlib.sha256(old.encode()).hexdigest(),'positive_control':'native and MIPS actual corrected AES suite passes'})
        raise Finished()
    return original_run(args,**kwargs)

subprocess.run=traced_run
try:
    try:aes.AesKeyLifecycleTests().test_wire_exchange_register_faults_and_retry()
    except Finished:pass
finally:subprocess.run=original_run
assert len(records)==2
report={'status':'PASS','predecessor_source_commit':'a8595454946e0f5b03a963b1273e5cb40da18bca','baseline_files_match_qualified_manifest':True,'cases':records,'scope':'Native ASan/UBSan with production functions and modeled register boundaries. Independent old functions are substituted into the same current fixture. No physical AES/L34 execution. Core dumps disabled.'}
(E/'negative-controls.json').write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps(report,indent=2))
