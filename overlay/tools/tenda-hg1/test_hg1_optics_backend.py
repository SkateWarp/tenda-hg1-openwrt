#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Compile/run only the memory-bus cold backend; suppress all unit values."""
import argparse
import ctypes as C
import importlib.util
import json
from pathlib import Path
import resource
import subprocess
import sys
import tempfile

ROOT=Path(__file__).resolve().parents[2]
SRC=ROOT/'package/utils/gpon-provision/src'
SOURCES=['hg1_optics.c','hg1_optics_backend.c','hg1_optics_sequence.c','hg1_optics_replay.c']
HARNESS=r'''
#include "hg1_optics_backend.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
int hg1_optics_replay_inject(const uint8_t *,size_t,unsigned,unsigned,unsigned,
 struct hg1_optics_replay_summary *,unsigned *);
int main(void) {
 uint8_t data[1566]={0};struct hg1_optics_replay_summary s;unsigned calls,stopped,tests=0;
 struct hg1_optics_codes codes;uint16_t samples[14];
 data[512]=133;data[264]=0x9c;data[265]=0x40;data[1440]=1;data[1356]=0x20;
 if(hg1_optics_cold_replay(data,sizeof(data),0,&s) || !s.simulated || s.hardware_access ||
    s.transmission_enabled || !s.cold_configured || !s.post_cold_configured ||
    s.fsu_pending || !s.ddm_valid) return 1;
 calls=s.reads+s.writes+s.delays+s.inhibit_requests;
 for(unsigned applied=0;applied<2;applied++) for(unsigned i=1;i<=calls;i++) {
  int e=hg1_optics_replay_inject(data,sizeof(data),0,i,applied?4:0,&s,&stopped);
  if(e!=-EIO || s.error!=-EIO || stopped!=i || s.hardware_access || s.transmission_enabled) return 2;
  tests++;
 }
 if(hg1_optics_replay_inject(data,sizeof(data),0,0,2,&s,&stopped)!=-ENODEV ||
    s.writes || s.reads!=3 || s.inhibit_requests!=1) return 3;
 if(hg1_optics_replay_inject(data,sizeof(data),0,0,1,&s,&stopped)!=-ETIMEDOUT ||
    s.simulated_elapsed_us<2000000 || s.simulated_elapsed_us>2100000 ||
    s.cold_configured || s.post_cold_configured) return 4;
 /* These are synthetic inputs. The old sequence wrapped the temperature
  * adjustment and reported successful DAC programming, unlike the planner. */
 for(unsigned i=0;i<14;i++) samples[i]=300;
 data[1558]=0;data[1559]=1;
 for(unsigned i=0;i<3;i++) {
  uint32_t target=i==0?200000000U:i==1?230000000U:UINT32_MAX/18U;
  for(unsigned j=0;j<4;j++) data[1546+j]=(uint8_t)(target>>(24-8*j));
  int pure=hg1_optics_fsu(data,sizeof(data),0,0x3c,2048,1024,samples,&codes);
  int replay=hg1_optics_replay_inject(data,sizeof(data),0,0,0,&s,&stopped);
  if(i==0 ? (pure || replay || !s.fsu_adjusted) :
     (pure!=-ERANGE || replay!=-ERANGE || s.error!=-ERANGE || s.fsu_adjusted || s.ddm_valid)) return 6;
 }
 for(unsigned n=0;n<1566;n++) {
  if(hg1_optics_cold_replay(data,n,0,&s)>=0 || s.reads || s.writes || s.delays || s.inhibit_requests) return 5;
 }
 printf("{\"passed\":true,\"baseline_operations\":%u,\"fault_cases\":%u,\"short_inputs\":1566,\"identity_rejected_before_writes\":true,\"timeout_bounded\":true,\"sticky_failure_no_replay\":true,\"fsu_thermal_overflow_cases\":3}\n",calls,tests);
 return 0;
}
'''

class Summary(C.Structure):
    _fields_=[('error',C.c_int)]+[(n,C.c_uint) for n in ('reads','writes','delays','inhibit_requests')]+[
        ('simulated_elapsed_us',C.c_uint64)]+[(n,C.c_bool) for n in (
        'simulated','hardware_access','transmission_enabled','cold_started','cold_configured',
        'post_cold_configured','fsu_pending','fsu_adjusted','ddm_valid')]

def run(args):
    with tempfile.TemporaryDirectory(prefix='hg1-optics-backend-test-') as name:
        tmp=Path(name);(tmp/'test.c').write_text(HARNESS)
        base=['cc','-std=gnu11','-O1','-g','-Wall','-Wextra','-Werror','-DHG1_OPTICS_BACKEND_TEST',
              '-I',str(SRC)]+[str(SRC/n) for n in SOURCES]
        subprocess.run(base+['-fsanitize=address,undefined','-fno-omit-frame-pointer','-no-pie',
                       str(tmp/'test.c'),'-o',str(tmp/'test')],check=True,capture_output=True)
        result=subprocess.run([str(tmp/'test')],capture_output=True,timeout=60)
        if result.returncode:
            return dict(passed=False,error='sanitized_backend_test_failed',exit_code=result.returncode)
        synthetic=json.loads(result.stdout)
        # The fixture includes the private memory bus source, so do not link
        # that translation unit twice. All production backend code is unchanged.
        sample_base=[arg for arg in base if arg != str(SRC/'hg1_optics_replay.c')]
        subprocess.run(sample_base+['-fsanitize=address,undefined','-fno-omit-frame-pointer','-no-pie',
                       str(ROOT/'tools/tenda-hg1/test_optics_samples.c'),'-o',str(tmp/'samples')],
                       check=True,capture_output=True)
        samples=subprocess.run([str(tmp/'samples')],capture_output=True,timeout=10,check=True)
        report=dict(schema_version=1,passed=True,synthetic=synthetic,
                    measurements=json.loads(samples.stdout),
                    scope='host compiled native backend, private simulated bus only',
                    hardware_access=False,flash_written=False,unit_values_suppressed=True,
                    ddm_valid_meaning='one simulated initial cycle: TX/RX/bias/temperature; VCC requires next phase')
        if args.factory_backup:
            subprocess.run(base+['-O2','-shared','-fPIC','-o',str(tmp/'backend.so')],check=True,capture_output=True)
            lib=C.CDLL(str(tmp/'backend.so'))
            lib.hg1_optics_cold_replay.argtypes=[C.POINTER(C.c_uint8),C.c_size_t,C.c_uint,C.POINTER(Summary)]
            sys.path.insert(0,str(args.re_source/'tools'))
            spec=importlib.util.spec_from_file_location('hg1_params',args.re_source/'tools/extract_rtl8290b_parameters.py')
            extractor=importlib.util.module_from_spec(spec);spec.loader.exec_module(extractor)
            lock=json.loads((args.re_source/'config/rtl8290b-parameters-lock.json').read_text())
            raw=extractor.historical_file(args.factory_backup.read_bytes(),lock['historical_config'])
            data=(C.c_uint8*len(raw)).from_buffer_copy(raw);status=Summary()
            err=lib.hg1_optics_cold_replay(data,len(raw),0,C.byref(status))
            archived={name:getattr(status,name) for name,_ in Summary._fields_}
            archived['provenance_verified']=True
            archived['calibration_values_suppressed']=True
            report['archived']=archived
            report['passed']=err==0 and status.cold_configured and status.post_cold_configured and status.simulated and not status.hardware_access and not status.transmission_enabled
        return report

def main():
    resource.setrlimit(resource.RLIMIT_CORE,(0,0))
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--re-source',type=Path,required=True)
    ap.add_argument('--factory-backup',type=Path)
    args=ap.parse_args()
    try: report=run(args)
    except (OSError,ValueError,KeyError,ImportError,subprocess.SubprocessError):
        report=dict(passed=False,error='offline_backend_test_failed')
    print(json.dumps(report,indent=2,sort_keys=True))
    return 0 if report['passed'] else 1

if __name__=='__main__':raise SystemExit(main())
