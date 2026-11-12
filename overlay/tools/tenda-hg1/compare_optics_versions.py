#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Compare optical program sections in three archived HG1 releases offline.

No module/CLI executes. Digests identify program evidence, never unit data.
This reports differences explicitly; matching loaders do not prove matching
FSU/TX runtime behavior in a different release.
"""
import argparse
import hashlib
import importlib
import json
from pathlib import Path
import struct
import sys
from audit_optics import read_regular

NAMES=('parameter_init','ddmi_a0_init','ddmi_a2_init','patch_code_a4_init',
       'apcIbiasInitCode_set','apcImodInitCode_set','apc_init','user_parameter_init',
       'temperature_get','temperature2_get','tx_init','rx_init','init4',
       'fsuDoneFlag_check','tx_mod_bias_set','rxPower_get','txPower2_get')

def sha(data):return hashlib.sha256(data).hexdigest()

def sections(data):
    if data[:7]!=b'\x7fELF\x01\x02\x01':raise ValueError('ELF format')
    h=struct.unpack_from('>HHIIIIIHHHHHH',data,16)
    offset,size,count,names_index=h[5],h[10],h[11],h[12]
    if h[1]!=8 or size!=40 or not 0<count<4096 or names_index>=count or offset+size*count>len(data):
        raise ValueError('ELF sections')
    headers=[struct.unpack_from('>10I',data,offset+i*size) for i in range(count)]
    def content(sh):
        if sh[4]+sh[5]>len(data):raise ValueError('ELF range')
        return data[sh[4]:sh[4]+sh[5]]
    names=content(headers[names_index]);result={}
    for sh in headers:
        if sh[0]>=len(names):raise ValueError('ELF name')
        name=names[sh[0]:].split(b'\0',1)[0].decode('ascii')
        if name.startswith('.text.'):
            raw=content(sh);result[name]=dict(offset=sh[4],size=len(raw),sha256=sha(raw))
    return result

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--re-source',type=Path,required=True)
    for year in ('2021','2022','2026'):ap.add_argument('--rootfs-'+year,type=Path,required=True)
    args=ap.parse_args();all_sections={};modules={};clis={}
    try:
        lock=json.loads(read_regular(args.re_source/'config/rtl8290b-startup-lock.json'))
        parameters=json.loads(read_regular(args.re_source/'config/rtl8290b-parameters-lock.json'))
        sys.path.insert(0,str(args.re_source/'tools'))
        extractor=importlib.import_module('extract_rtl8290b_parameters')
        for year in ('2021','2022','2026'):
            root=getattr(args,'rootfs_'+year)
            module=read_regular(root/'lib/modules/europa_drv.ko')
            cli=read_regular(root/'bin/europacli')
            all_sections[year]=sections(module)
            modules[year]=dict(size=len(module),sha256=sha(module))
            clis[year]=dict(size=len(cli),sha256=sha(cli))
            if year=='2026':
                if sha(module)!=lock['optical_module']['sha256']:raise ValueError('module lock')
                for span in lock['optical_module']['sections']:
                    raw=module[span['offset']:span['offset']+span['size']]
                    if sha(raw)!=span['sha256']:raise ValueError('section lock')
                default=extractor.default_file(cli,parameters['cli'])
                if default[512]!=133:raise ValueError('A4 count')
        evidence=[]
        for suffix in NAMES:
            name='.text.rtl8290b_'+suffix
            entries={year:all_sections[year].get(name) for year in all_sections}
            same=bool(entries['2021'] and entries['2026'] and all(
                entries['2021'][k]==entries['2026'][k] for k in ('size','sha256')))
            evidence.append(dict(section=name,releases=entries,legacy_and_v26_code_identical=same))
        tables={}
        for year in all_sections:
            cli=read_regular(getattr(args,'rootfs_'+year)/'bin/europacli')
            tables[year]=dict(v26_A4_table_occurrences=cli.count(default[512:646]),
                              note='table presence alone does not verify older CLI call sites')
        report=dict(schema_version=1,passed=True,modules=modules,cli_programs=clis,
                    code_comparison=evidence,A4_table_comparison=tables,
                    legacy_2021_2022_identical=modules['2021']==modules['2022'],
                    v26_startup_lock_sections_verified=len(lock['optical_module']['sections']),
                    implemented_runtime_contract='V26 RTL8290B native reviewed startup',
                    release_parity_claimed=False,hardware_qualified=False,
                    unit_calibration_values_in_report=False)
    except (OSError,ValueError,KeyError,ImportError,struct.error):
        report=dict(passed=False,error='optics_version_evidence_failed')
    print(json.dumps(report,indent=2,sort_keys=True))
    return 0 if report['passed'] else 1

if __name__=='__main__':raise SystemExit(main())
