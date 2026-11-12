#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Offline HG1 calibration tests. No vendor instruction or device executes.

The independent native RE implementation is compiled with a memory-only bus
as an oracle. Archived parameters are kept in memory; output contains counts
and booleans only. No raw values, unit identifiers or calibration hashes print.
"""
import argparse
import ast
import ctypes as C
import importlib.util
import json
from pathlib import Path
import random
import resource
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / 'package/utils/gpon-provision/src'
U8, U16, U32 = C.c_uint8, C.c_uint16, C.c_uint32


class Plan(C.Structure):
    _fields_ = [(n, U32) for n in ('fsu_target', 'tx_reference', 'tx_scale', 'tx_offset',
        'rx_quadratic', 'rx_linear', 'rx_offset', 'rx_zero', 'rx_cal_a', 'rx_cal_b',
        'rx_cal_offset', 'rx_compensation')] + [(n, U16) for n in (
        'initial_bias', 'initial_modulation', 'fsu_reference', 'initial_register_count')] + [
        (n, U8) for n in ('mode', 'apc_uses_lut', 'loop_mode', 'hardware_loop_bits',
        'apd_uses_lut', 'fsu_pending', 'fsu_adjustment_enabled', 'fsu_stock_defaults_required',
        'fsu_interval_ticks', 'apc_gain', 'erc_gain', 'average_current_gain', 'tx_reference_gain',
        'tx_erc_patch', 'rx_minimum_unbounded')] + [('temperature_bias', C.c_int8)]


class Codes(C.Structure):
    _fields_ = [('bias', U16), ('modulation', U16), ('write_mask', U8)]


class Register(C.Structure):
    _fields_ = [('address', U16), ('value', U8)]


ORACLE = r'''
#include "stub.h"
#include "rtl8290b-startup.c"
static u8 memory[1024],writes[1024];
static const u16 *temperatures;
static unsigned temp_index;
int regmap_read(struct regmap *m,unsigned r,unsigned *v)
{
 (void)m; if (r>=1024 || !v) return -EINVAL;
 if(r==0x302) *v=temperatures[temp_index/2]>>1;
 else if(r==0x303) *v=(temperatures[temp_index/2]&1)<<7;
 else *v=memory[r];
 if(r==0x302 || r==0x303) temp_index++;
 return 0;
}
int regmap_write(struct regmap *m,unsigned r,unsigned v)
{ (void)m; if(r>=1024 || v>255)return -EINVAL; memory[r]=v; writes[r]=1; return 0; }
int regmap_write_bits(struct regmap *m,unsigned r,unsigned mask,unsigned v)
{ unsigned old; int e=regmap_read(m,r,&old); return e?e:regmap_write(m,r,(old&~mask)|(v&mask)); }
void usleep_range(unsigned long a,unsigned long b) { (void)a;(void)b; }
long schedule_timeout_uninterruptible(long t) { (void)t; return 0; }
static void reset(const u16 *t) { memset(memory,0,sizeof(memory));memset(writes,0,sizeof(writes));temperatures=t;temp_index=0; }
static void codes(unsigned *out) {
 out[0]=writes[0x236]?((unsigned)memory[0x236]<<4)|(memory[0x238]&15):0;
 out[1]=writes[0x237]?((unsigned)memory[0x237]<<4)|(memory[0x238]>>4):0;
 out[2]=(writes[0x236]?1:0)|(writes[0x237]?2:0);
}
int native_apc(const u8 *d,unsigned mode,const u16 *t,unsigned *out) {
 struct regmap map={0};struct rtl8290b_startup s={.map=&map,.mode=mode};
 reset(t);int e=rtl8290b_apc_init(&s,d,1566);if(!e)codes(out);return e;
}
int native_fsu(const u8 *d,unsigned mode,unsigned status,unsigned bias,unsigned mod,const u16 *t,unsigned *out) {
 struct regmap map={0};struct rtl8290b_startup s={.map=&map,.mode=mode,.apc_configured=true,.fsu_pending=d[1440]&&!d[1507]};
 reset(t);memory[0x31d]=status;memory[0x320]=mod>>4;memory[0x321]=bias>>4;memory[0x322]=((mod&15)<<4)|(bias&15);
 int e=rtl8290b_fsu_check(&s,d,1566);if(!e)codes(out);return e;
}
unsigned native_rx_cal(const u8 *d,unsigned a) { return rtl8290b_rx_calibrate(d,a); }
unsigned native_gain(unsigned n) { return rtl8290b_gain_factor[n]; }
int native_validate(const u8 *d,unsigned mode) { return rtl8290b_startup_validate(d,1566,mode); }
'''


def run(args):
    checks = []
    def check(name, passed, **facts):
        checks.append(dict(check=name, passed=bool(passed), **facts))
        if not passed:
            raise ValueError(name)
    with tempfile.TemporaryDirectory(prefix='hg1-optics-tests-') as name:
        tmp = Path(name)
        subprocess.run(['cc', '-std=c99', '-O2', '-Wall', '-Wextra', '-Werror', '-shared', '-fPIC',
                        str(SRC / 'hg1_optics.c'), '-o', str(tmp / 'portable.so')], check=True, capture_output=True)
        tree = ast.parse((args.re_source / 'tests/test_rtl8290b_startup.py').read_text())
        stub = next(ast.literal_eval(n.value) for n in tree.body if isinstance(n, ast.Assign)
                    and any(isinstance(t, ast.Name) and t.id == 'STUB' for t in n.targets))
        (tmp / 'linux').mkdir(); (tmp / 'stub.h').write_text(stub)
        for name in ('bitops','delay','errno','iopoll','kernel','math64','regmap','slab','sched','types'):
            (tmp / 'linux' / (name + '.h')).write_text('#include "stub.h"\n' if name != 'errno'
                                                     else '#include_next <linux/errno.h>\n')
        for name in ('rtl8290b-startup.c','rtl8290b-startup.h'):
            (tmp / name).write_bytes((args.re_source / 'src/drivers/mfd' / name).read_bytes())
        (tmp / 'oracle.c').write_text(ORACLE)
        subprocess.run(['cc','-std=gnu11','-O2','-shared','-fPIC','-I',str(tmp),str(tmp/'oracle.c'),
                        '-o',str(tmp/'native.so')],check=True,capture_output=True)
        lib=C.CDLL(str(tmp/'portable.so')); native=C.CDLL(str(tmp/'native.so'))
        ptr=C.POINTER(U8); tp=C.POINTER(U16)
        lib.hg1_optics_parse.argtypes=[ptr,C.c_size_t,C.c_uint,C.POINTER(Plan)]
        lib.hg1_optics_apc.argtypes=[ptr,C.c_size_t,C.c_uint,tp,C.POINTER(Codes)]
        lib.hg1_optics_fsu.argtypes=[ptr,C.c_size_t,C.c_uint,C.c_uint,C.c_uint,C.c_uint,tp,C.POINTER(Codes)]
        lib.hg1_optics_initial_register.argtypes=[ptr,C.c_size_t,C.c_uint,C.c_uint,C.POINTER(Register)]
        lib.hg1_optics_temperature_index.argtypes=[tp,C.POINTER(C.c_uint)]
        lib.hg1_optics_ddm_rx.argtypes=[ptr,C.c_size_t,C.c_uint,C.POINTER(U32),C.POINTER(U32)]
        native.native_apc.argtypes=[ptr,C.c_uint,tp,C.POINTER(C.c_uint)]
        native.native_fsu.argtypes=[ptr,C.c_uint,C.c_uint,C.c_uint,C.c_uint,tp,C.POINTER(C.c_uint)]
        native.native_rx_cal.argtypes=[ptr,C.c_uint]; native.native_rx_cal.restype=U32
        native.native_validate.argtypes=[ptr,C.c_uint]
        rng=random.Random(8290)
        data=bytearray(1566);data[512]=133
        blob=lambda d:(U8*len(d)).from_buffer_copy(d)
        p=Plan();check('synthetic_format',lib.hg1_optics_parse(blob(data),len(data),0,C.byref(p))==0 and p.initial_register_count==517)
        # Exhaust every truncated extent and verify output preservation.
        C.memset(C.byref(p),0xa5,C.sizeof(p));sentinel=bytes(p)
        check('all_truncated_sizes_rejected_without_output',all(lib.hg1_optics_parse(blob(data),n,0,C.byref(p))<0 and bytes(p)==sentinel for n in range(1566)),cases=1566)
        count_ok=True
        for value in range(256):
            d=bytearray(data);d[512]=value
            count_ok &= (lib.hg1_optics_parse(blob(d),len(d),0,C.byref(p))==0)==(value==133)
        check('A4_extent_fail_closed',count_ok,cases=256)
        d=bytearray(data)
        for i in range(384): d[i]=(i*11+7)&255
        for i in range(133): d[513+i]=(i*13+9)&255
        reg=Register();ok=True
        for i in range(517):
            e=lib.hg1_optics_initial_register(blob(d),len(d),0,i,C.byref(reg))
            expected=(i,d[i]) if i<384 else (i-384+512,d[i-384+513])
            ok &= e==0 and (reg.address,reg.value)==expected
        check('initial_register_mapping_and_A4_count_skip',ok,cases=517)
        apc_ok=fsu_ok=rx_ok=temp_ok=True
        for trial in range(400):
            d=bytearray(data);mode=trial%3
            d[1501]=trial%2;d[1424]=trial%4
            struct.pack_into('>HH',d,1420,rng.randrange(4096),rng.randrange(4096))
            for i in range(302): d[1024+i]=rng.randrange(256)
            samples=[rng.randrange(512) for _ in range(14)];t=(U16*14)(*samples)
            c=Codes(); oracle=(C.c_uint*3)()
            e=lib.hg1_optics_apc(blob(d),len(d),mode,t,C.byref(c));ne=native.native_apc(blob(d),mode,t,oracle)
            apc_ok &= e==ne==0 and (c.bias,c.modulation,c.write_mask)==tuple(oracle)
            index=C.c_uint();clamped=sorted(min(383,max(233,x)) for x in samples)
            temp_ok &= lib.hg1_optics_temperature_index(t,C.byref(index))==0 and index.value==sum(clamped[2:12])//10-233
            d[1440]=1;struct.pack_into('>I',d,1354,8192)
            struct.pack_into('>I',d,1546,0 if trial%7==0 else rng.randrange(1,90001))
            struct.pack_into('>I',d,1554,0 if trial%7==0 else rng.randrange(1,90001))
            struct.pack_into('>H',d,1558,0 if trial%9==0 else rng.randrange(233,384))
            bias=rng.randrange(4096);mod=rng.randrange(4096);status=0x30 if trial%3 else 0
            e=lib.hg1_optics_fsu(blob(d),len(d),mode,status,bias,mod,t,C.byref(c))
            ne=native.native_fsu(blob(d),mode,status,bias,mod,t,oracle)
            fsu_ok &= e==ne and (e!=0 or (c.bias,c.modulation,c.write_mask)==tuple(oracle))
            for offset in (1350,1354,1358):struct.pack_into('>I',d,offset,rng.getrandbits(32))
            d[1541]=trial%2
            rx=[rng.getrandbits(32) for _ in range(60)];out=U32()
            e=lib.hg1_optics_ddm_rx(blob(d),len(d),mode,(U32*60)(*rx),C.byref(out))
            rx_ok &= e==0 and out.value==native.native_rx_cal(blob(d),sum(sorted(rx)[5:55])//50)
        check('APC_explicit_LUT_all_modes_matches_native',apc_ok,cases=400)
        check('temperature_trimmed_clamped_sampling',temp_ok,cases=400)
        check('FSU_status_defaults_temperature_rounding_matches_native',fsu_ok,cases=400)
        check('RX_trimmed_calibration_matches_native',rx_ok,cases=400)
        # Real archive: verified extraction and two independently implemented
        # parsers, without emitting bytes, coefficients, DACs or comparisons.
        archive=None
        if args.factory_backup:
            sys.path.insert(0, str(args.re_source / 'tools'))
            spec=importlib.util.spec_from_file_location('hg1_parameter_extractor',args.re_source/'tools/extract_rtl8290b_parameters.py')
            module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
            lock=json.loads((args.re_source/'config/rtl8290b-parameters-lock.json').read_text())
            raw=module.historical_file(args.factory_backup.read_bytes(),lock['historical_config'])
            d=blob(raw);p=Plan();c=Codes();oracle=(C.c_uint*3)();t=(U16*14)(*([300]*14))
            portable=lib.hg1_optics_parse(d,len(raw),0,C.byref(p))
            original=native.native_validate(d,0)
            apc=lib.hg1_optics_apc(d,len(raw),0,t,C.byref(c))
            native_apc=native.native_apc(d,0,t,oracle)
            check('archived_verified_parameters_parse_and_APC_match',portable==original==apc==native_apc==0 and
                  (c.bias,c.modulation,c.write_mask)==tuple(oracle))
            archive=dict(provenance_verified=True,parser_valid=True,apc_contract_matches=True,
                         fsu_stock_defaults_required=bool(p.fsu_stock_defaults_required),
                         calibration_values_suppressed=True,hardware_qualified=False)
        return dict(schema_version=1,passed=True,checks=checks,archived=archive,
                    scope='host native code and simulated memory bus; no vendor execution or hardware',
                    credentials_policy='No unit values, raw calibration, passwords, identities or calibration hashes')


def main():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--re-source',type=Path,required=True)
    ap.add_argument('--factory-backup',type=Path)
    args=ap.parse_args()
    try: report=run(args)
    except (OSError,ValueError,KeyError,ImportError,subprocess.SubprocessError):
        # Exceptions/subprocess diagnostics can contain data: suppress them.
        print(json.dumps(dict(passed=False,error='offline_calibration_test_failed')))
        return 1
    print(json.dumps(report,indent=2,sort_keys=True))
    return 0


if __name__=='__main__':raise SystemExit(main())
