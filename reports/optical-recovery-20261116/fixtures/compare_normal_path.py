#!/usr/bin/env python3
"""Compare the complete synthetic BOSA startup trace before and after the change."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import resource
import subprocess

parser=argparse.ArgumentParser(description=__doc__)
for name in ('source-tree','prior-owner','prior-sequence','output'):
    parser.add_argument('--'+name,type=Path,required=True)
args=parser.parse_args()
resource.setrlimit(resource.RLIMIT_CORE,(0,0))
base_env=dict(os.environ)
for name in ('HG1_OPTICS_OWNER','HG1_OPTICS_SEQUENCE','HG1_OPTICS_TRACE_OUTPUT'):
    base_env.pop(name,None)
for name,extra in [('old',{'HG1_OPTICS_OWNER':str(args.prior_owner.resolve()),'HG1_OPTICS_SEQUENCE':str(args.prior_sequence.resolve())}),('new',{})]:
    env=dict(base_env,**extra,HG1_OPTICS_TRACE_OUTPUT=str((args.output/(name+'-normal.trace')).resolve()))
    with (args.output/(name+'-normal-test.log')).open('wb') as log:
        subprocess.run(['python3','-s','tools/tenda-hg1/test_optics_runtime.py'],cwd=args.source_tree,env=env,stdout=log,stderr=subprocess.STDOUT,check=True,timeout=60)
a=(args.output/'old-normal.trace').read_bytes()
b=(args.output/'new-normal.trace').read_bytes()
assert a==b and len(a.splitlines())>1000
report={'status':'PASS','normal_trace_operations':len(a.splitlines()),'trace_sha256':hashlib.sha256(a).hexdigest(),'exact_byte_equality':True,'old_owner_and_sequence_from_compiled_predecessor':'772d0189947b7dfb3f43c4148032e3da4f8cb30b','fixture_sha256':hashlib.sha256((args.source_tree/'tools/tenda-hg1/optics_runtime_test.c').read_bytes()).hexdigest(),'scope':'Native sanitized successful startup with clear ADC gate. Actual preceding owner+sequence and current owner+sequence use the same synthetic replies. Every BOSA read/write and delay is compared; GPIO and ASIC electrical behavior are not traced or qualified.'}
(args.output/'normal-path-comparison.json').write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps(report,indent=2))
