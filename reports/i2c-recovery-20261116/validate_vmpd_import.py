#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compare selected private Ghidra exports with pinned ELF instruction words."""
from pathlib import Path
import argparse
import csv,json,hashlib,struct
parser=argparse.ArgumentParser(description=__doc__)
for name in ('exports','module','output'):parser.add_argument('--'+name,type=Path,required=True)
args=parser.parse_args();G=args.exports;P=args.module
if not __debug__:raise RuntimeError('Assertions must remain enabled')
def rows(p):return list(csv.DictReader(p.open(),delimiter='\t'))
module_hash=hashlib.sha256(P.read_bytes()).hexdigest()
assert module_hash=='42c4bc1e8fa793d7c3091c565110f6646606adee4cc1cebabe270287c126975b'
functions={r['name']:r for r in rows(G/'functions.tsv')};results=[]
raw=P.read_bytes();assert raw[:7]==b'\x7fELF\x01\x02\x01'
shoff=struct.unpack_from('>I',raw,32)[0];shsize,shnum,shstr=struct.unpack_from('>HHH',raw,46)
sections=[struct.unpack_from('>10I',raw,shoff+i*shsize) for i in range(shnum)]
def contents(section):return raw[section[4]:section[4]+section[5]]
def string(table,offset):return table[offset:table.index(0,offset)].decode()
names=contents(sections[shstr]);section_names=[string(names,s[0]) for s in sections]
symbols={}
for section in sections:
 if section[1]==2:
  strings=contents(sections[section[6]]);data=contents(section)
  for off in range(0,len(data),section[9]):
   n,value,size,info,other,si=struct.unpack_from('>IIIBBH',data,off)
   symbols[string(strings,n)]=(value,size,si)
for name,points in [('_rtl8290b_vmpd_get',[0xa8,0xb0,0xb8]),('rtl8290b_vmpdCal_get',[0x5c,0x64,0x6c,0x70,0x7c])]:
 start,size,si=symbols[name];data=contents(sections[si]);relocs={}
 for section in sections:
  if section[1]==9 and section[7]==si:
   rel=contents(section)
   for off in range(0,len(rel),section[9]):
    address,info=struct.unpack_from('>II',rel,off);relocs[address]=info&255
 asm=rows(G/(name+'.asm.tsv'));f=functions[name]
 assert int(f['body_bytes'])==size==len(asm)*4
 checked=masked=0;exports={}
 for row in asm:
  off=start+int(row['function_offset'],16);actual=int(row['relocated_bytes'],16)
  original=int.from_bytes(data[off:off+4],'big');kind=relocs.get(off)
  mask=0xffffffff if kind is None else 0xfc000000 if kind==4 else 0xffff0000 if kind in(5,6) else None
  assert mask is not None,(name,off,kind)
  assert (actual&mask)==(original&mask),(name,off)
  if kind is None:checked+=4
  else:masked+=1
  exports[off-start]=actual
 for off in points:assert start+off not in relocs and off in exports
 results.append({'name':name,'elf_function_bytes':size,'exported_bytes':len(asm)*4,'fully_matched_nonrelocated_bytes':checked,'relocation_words_masked':masked,'selected_control_offsets':[hex(v) for v in points],'selected_control_words_exact':True})
report={'status':'PASS','module_sha256':module_hash,'functions':results,'mismatches':0,'scope':'Complete selected instruction spans compared with pinned ELF. Nonrelocated words are exact; relocated words compare only opcode/register bits, excluding relocation operands. Selected empty-store, status, sample increment/add/loop/divisor points have no relocations. This does not validate all REL arithmetic, inferred decompiler types or peripheral behavior.'}
args.output.write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2))
