from pathlib import Path
import sys, subprocess, resource, json, hashlib

resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
B=Path('/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware')
L=Path('/home/anyelo/hg1-aes-rekey-recovery-20261116')
E=Path('/mnt/e/ONT/hg1-aes-rekey-recovery-20261116')
ETH=B/'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek'
sys.path.insert(0,str(B/'tools/tenda-hg1'))
import test_aes_key_lifecycle as aes
from test_tx_lifetime import function

baseline=(L/'baseline/luna_aes.inc').read_text()
manifest=json.loads(Path('/mnt/e/ONT/hg1-aes-offload-fence-20261116/candidate-artifacts/build-manifest.json').read_text())
expected=next(v['sha256'] for v in manifest['sources'] if v['path'].endswith('/luna_aes.inc'))
assert hashlib.sha256(baseline.encode()).hexdigest()==expected
old=function(baseline,'gpon_aes_arm_switch')
old_adapter=old.replace('gpon_aes_arm_switch(', 'predecessor_arm(')+'''
static int gpon_aes_arm_switch(u32 frame, enum luna_aes_arm_result *result)
{ *result=LUNA_AES_ARM_INTACT; return predecessor_arm(frame); }
'''
original_run=subprocess.run
records=[]
class Finished(BaseException):pass

def run(args,**kwargs):
    if args[0]!='cc':return original_run(args,**kwargs)
    tmp=Path(args[args.index('-o')+1]).parent
    fixture=B/'tools/tenda-hg1/aes_key_lifecycle_test.c'
    source=fixture.read_text()
    # The old function did not close CPU admission before a comparator write.
    # Relax only that newer boundary assertion in BOTH controls, so these two
    # counterexamples reach recovery and physical-role behavior independently.
    source=source.replace('if(!park)CHECK(!luna_gpon_data_ready());','')
    preamble=source[:source.index('int main(void)')]
    cases=[('uncertain-generation','int main(void) { uncertain_bank_recovery(); return 0; }\n',
            b'onu.key_recovery && !onu.key_staged'),
           ('second-distinct-schedule','''int main(void) {
    reset();model_enabled=true;CHECK(request()==6);
    CHECK(message(7,PLM_DS_KEY_SWITCH,200)==1);
    model_frame(201);model_active_key();
    CHECK(message(7,PLM_DS_KEY_SWITCH,1000)==1);
    model_frame(1001);model_active_key();
    return 0;
}\n''', b'model_bank[model_active][word]')]
    current=(ETH/'luna_aes.inc').read_text()
    replacement=current.replace(function(current,'gpon_aes_arm_switch'),old_adapter)
    assert replacement!=current
    for name,main,expected_error in cases:
        c=tmp/(name+'.c');c.write_text(preamble+main)
        for control,inc,fails in [('positive',current,False),('predecessor',replacement,True)]:
            (tmp/'luna_aes.inc').write_text(inc)
            binary=tmp/(name+'-'+control)
            command=[str(c) if a==str(fixture) else a for a in args]
            command[-1]=str(binary);command.insert(1,'-Wno-unused-function')
            original_run(command,check=True,capture_output=True)
            result=original_run([str(binary)],capture_output=True,timeout=45)
            (E/(name+'-'+control+'.log')).write_bytes(result.stdout+result.stderr)
            if fails:
                assert result.returncode==-6 and expected_error in result.stderr,result.stderr.decode()
            else:assert result.returncode==0,result.stderr.decode()
            records.append({'case':name,'control':control,'returncode':result.returncode})
    raise Finished()

subprocess.run=run
try:
    try:aes.AesKeyLifecycleTests().test_wire_exchange_register_faults_and_retry()
    except Finished:pass
finally:subprocess.run=original_run
assert len(records)==4
report={'status':'PASS','baseline_source':'b966eaf3464a69dc4e485db2997f3f6ac05f5c92',
        'baseline_matches_compiled_manifest':True,'old_arm_sha256':hashlib.sha256(old.encode()).hexdigest(),
        'controls':records,'scope':'Native ASan/UBSan. Original predecessor arm body wrapped only for the new private result parameter. The uncertain-write case misses the same-generation recovery; the distinct-schedule case promotes the previous key in an explicit two-role peripheral model. Both corrected controls pass with the same relaxed transient-admission assertion. No physical bank or encrypted-traffic qualification. Core dumps disabled.'}
(E/'negative-transactions.json').write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps(report,indent=2))
