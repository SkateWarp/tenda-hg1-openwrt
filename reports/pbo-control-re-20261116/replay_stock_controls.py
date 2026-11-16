#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Replay stock PBO controls and the polarity lookup with modeled I/O only."""
from pathlib import Path
import argparse,sys,json,hashlib,resource
resource.setrlimit(resource.RLIMIT_CORE,(0,0))
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--reference-root',type=Path,required=True)
parser.add_argument('--output',type=Path,required=True)
opts=parser.parse_args()
if opts.output.exists():parser.error('output exists; preserve previous evidence and select a new path')
sys.path.insert(0,str(opts.reference_root.resolve()/'tools'))
from gpon_mode_audit import ModeAudit,FUNCTIONS,OUTPUT
class Probe(ModeAudit):
    def instruction(self,pc):
        if pc==getattr(self,'input_entry',None) and self.input_word is not None:
            self.output[:4]=self.input_word.to_bytes(4,'big');self.input_word=None
        return super().instruction(pc)
a=Probe();assert a.report['stock_sha256']=='0a6653e78b44c12aa42c1e050b2444f390b8d1d9adeda81a576d2421f23e011d'
extra={'ds_state':(0x8014ec34,80),'ds_ready':(0x8014eb94,80),'polarity_set':(0x80138adc,80),'polarity_get':(0x80138c4c,96)}
spans=[]
for name,(start,size) in extra.items():
    a.code.update({pc:a.words(pc,1)[0] for pc in range(start,start+size,4)})
    spans.append({'name':name,'address':hex(start),'bytes':size,'sha256':hashlib.sha256(a.data[start-0x80000000:start-0x80000000+size]).hexdigest()})
old=FUNCTIONS['sid_binding'];results=[]
def run(name,start,size,args,**kwargs):
    FUNCTIONS['sid_binding']=(start,size)
    a.input_entry=start;a.input_word=kwargs.pop('input_word',None)
    r=a.run(operation='sid_binding',args=args,**kwargs)
    assert r['stopped'] is None and not r['uninitialized_reads'],r
    d={'case':name,'args':[hex(x) for x in args],'model_inputs':kwargs,'return':r['return'],'trace':r['trace'],'actions':r['actions'],'output_word':r['output'][0]}
    results.append(d);return r
try:
    for state in (0,1):
        for seed in (0,1,0xffffffff,0x80000100):
            r=run('DS enable state',0x8014e560,56,[state],seed=seed)
            assert r['return']==0 and r['actions']==[['field_write',980,1871,state]]
            assert r['trace']==[['read',0xf0a0ac,seed],['write',0xf0a0ac,(seed&~1)|state]]
            for applied in (False,True):
                for fault in (1,2):
                    for error in (-5,-110,-121):
                        bad=run('DS state I/O failure',0x8014e560,56,[state],seed=seed,applied=applied,fault=fault,error=error)
                        assert bad['return']==-1 and bad['trace']==r['trace'][:fault], {'state':state,'seed':seed,'applied':applied,'fault':fault,'error':error,'actual_return':bad['return'],'expected_trace':r['trace'][:fault],'actual_trace':bad['trace']}
    for state in (2,0x80000000,0xffffffff):
        r=run('DS invalid state',0x8014e560,56,[state]);assert r['return']!=0 and not r['trace'] and not r['actions']
    for name,start,reg,offset,field in [('DS state',0x8014ec34,980,0xf0a0ac,1871),('DS initialization',0x8014eb94,985,0xf0a0c0,1885)]:
        for seed in (0,1,0xfffffffe,0xffffffff):
            r=run(name,start,80,[OUTPUT],seed=seed);assert not r['return'] and r['trace']==[['read',offset,seed]] and r['output'][0]==(seed&1)
        r=run(name+' null',start,80,[0]);assert r['return']!=0 and not r['trace']
    for state in (0,1):
        r=run('Original polarity setter',0x80138adc,80,[state]);assert r['return']!=0 and not r['trace'] and r['actions']==[['field_write',258,743,state^1]]
    r=run('Original polarity getter',0x80138c4c,96,[OUTPUT]);assert r['return']!=0 and not r['trace'] and r['output'][0]==0xa5a5a5a5
    for entry,size,args in [(0x80138adc,80,[0]),(0x80138adc,80,[1]),(0x80138c4c,96,[OUTPUT])]:
        r=run('Original polarity uninitialized guard',entry,size,args,initialized=0)
        assert r['return']==15 and not r['trace'] and not r['actions']
    for state in (2,0xffffffff):
        r=run('Original polarity invalid argument',0x80138adc,80,[state])
        assert r['return']==1 and not r['trace'] and not r['actions']
    r=run('Original polarity null output guard',0x80138c4c,96,[0])
    assert r['return']==7 and not r['trace'] and not r['actions']
    for helper in ('scalar_read','scalar_write'):
        entry,size=FUNCTIONS[helper]
        r=run('Direct HAL invalid selector pair',entry,size,[258,743,OUTPUT],input_word=0)
        assert r['return']==7 and not r['trace']
    for seed in (0,0xffffffff,0x12345678):
        for value in (0,1):
            start,size=FUNCTIONS['scalar_write'];r=run('Direct HAL selector 264',start,size,[264,743,OUTPUT],seed=seed,input_word=value)
            assert not r['return'] and r['trace']==[['read',0x22090,seed],['write',0x22090,(seed&~4)|(value<<2)]]
        start,size=FUNCTIONS['scalar_read'];r=run('Direct HAL selector 264 read',start,size,[264,743,OUTPUT],seed=seed)
        assert not r['return'] and r['output'][0]==((seed>>2)&1) and r['trace']==[['read',0x22090,seed]]
finally:FUNCTIONS['sid_binding']=old
out={'status':'PASS','stock_sha256':a.report['stock_sha256'],'instruction_spans':spans,'cases':results,'case_count':len(results),'scope':'Original stock functions and original HAL lookup execute as MIPS instructions in the existing validated interpreter. Physical I/O and failure injection are synthetic. No stock bytes were patched. Direct HAL selector probes are explicit modeled callers, not the original optical-polarity API.','limits':['No physical drain, optical polarity, boot invocation or GPIO behavior qualification.','DS disable performs one control-word RMW in this code; implicit ASIC effects remain unknown.','Original polarity API field lookup fails before physical I/O in the software replay.']}
p=opts.output
with p.open('x') as stream:stream.write(json.dumps(out,indent=2)+'\n')
print(json.dumps({'status':out['status'],'cases':len(results),'original_polarity_getter_return':next(c['return'] for c in results if c['case']=='Original polarity getter'),'direct_HAL_last_return':r['return']}))
