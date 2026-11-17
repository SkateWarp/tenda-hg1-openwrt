#!/usr/bin/env python3
"""Check final sysupgrade/factory bytes, metadata and stock-loader RAM bounds."""
from pathlib import Path
import hashlib
import io
import json
import struct
import subprocess
import tarfile
import zlib
from flash_layout import END, KERNEL_LIMIT, LAYOUT, OVERLAY, ROOT, ROOTFS_LIMIT, START
from package_image import PREFIX
BASE=Path(__file__).resolve().parents[2]
OUT=BASE/'artifacts/hg1'

def inspect(directory=OUT):
    k=(directory/'unsigned-kernel.bin').read_bytes();r=(directory/'unsigned-rootfs.bin').read_bytes()
    image=directory/'hg1-sysupgrade.bin';factory=(directory/'hg1-stock-migration.bin').read_bytes()
    checks={}
    with tarfile.open(image,'r:') as tar:
        members=tar.getmembers();names=[m.name for m in members]
        checks['exact_archive_members']=names==[PREFIX+'/'+n for n in ('CONTROL','LAYOUT','SHA256SUMS','kernel','root')]
        checks['only_plain_files']=all(m.isfile() and m.size<=ROOTFS_LIMIT for m in members)
        if not all(checks.values()):raise ValueError('Invalid archive members')
        get=lambda n:tar.extractfile(PREFIX+'/'+n).read()
        checks['kernel_exact']=get('kernel')==k
        checks['rootfs_exact']=get('root')==r
        checks['layout']=get('LAYOUT')==(LAYOUT+'\n').encode()
        sums=''.join(hashlib.sha256(d).hexdigest()+'  '+n+'\n' for n,d in (('kernel',k),('root',r)))
        checks['member_hashes']=get('SHA256SUMS')==sums.encode()
    metadata=json.loads(subprocess.check_output([str(BASE/'staging_dir/host/bin/fwtool'),'-q','-i','-',str(image)]))
    checks['openwrt_metadata_board']='tenda,hg1' in metadata.get('supported_devices',[])
    checks['factory_size_and_kernel']=len(factory)==END-START and factory[:len(k)]==k
    checks['factory_rootfs']=factory[ROOT-START:ROOT-START+len(r)]==r
    checks['factory_erased_gaps']=factory[len(k):ROOT-START]==b'\xff'*(ROOT-START-len(k)) and factory[ROOT-START+len(r):OVERLAY-START]==b'\xff'*(OVERLAY-ROOT-len(r))
    checks['overlay_first_boot_marker']=factory[OVERLAY-START:OVERLAY-START+4]==bytes.fromhex('deadc0de') and factory[OVERLAY-START+4:]==b'\xff'*(END-OVERLAY-4)
    elf=next((BASE/'build_dir').glob('target-*/linux-realtek-luna_taroko/linux-*/vmlinux')).read_bytes()
    if elf[:6]!=b'\x7fELF\x01\x02':raise ValueError('Not ELF32 big endian')
    phoff=struct.unpack_from('>I',elf,28)[0];phsize,phnum=struct.unpack_from('>HH',elf,42)
    spans=[]
    for i in range(phnum):
        kind,off,vaddr,paddr,filesize,memsize,flags,align=struct.unpack_from('>8I',elf,phoff+i*phsize)
        if kind==1:spans.append((vaddr,vaddr+memsize))
    checks['kernel_bss_below_loader_buffer']=bool(spans) and max(e for b,e in spans)<0x80800000
    checks['transfer_buffer_below_reserved_memory']=0x80800000+len(factory)<=0x816ff000
    checks['kernel_stored_buffer_below_reserved_memory']=0x80800000+KERNEL_LIMIT<=0x816ff000
    return dict(status='PASS' if all(checks.values()) else 'FAIL',checks=checks,
        scope='Offline component identity, stock-loader addresses and packaging. No physical install, optical or persistence test.',
        firmware_layout=LAYOUT,metadata=metadata,flash_write_offset=hex(START),bootloader_included=False,
        kernel_load_spans=[[hex(b),hex(e)] for b,e in spans],
        factory_crc32=f'{zlib.crc32(factory):08x}',
        artifacts={name:dict(bytes=(directory/name).stat().st_size,sha256=hashlib.sha256((directory/name).read_bytes()).hexdigest())
                   for name in ('hg1-sysupgrade.bin','hg1-stock-migration.bin')})
def write_stock_instructions(report):
    if report['status'] != 'PASS':
        raise ValueError('Installation instructions require passing package checks')
    factory = report['artifacts']['hg1-stock-migration.bin']
    if report['firmware_layout'] != LAYOUT or factory['bytes'] != END - START:
        raise ValueError('Unexpected migration layout or size')
    template = (BASE / 'tools/tenda-hg1/STOCK-UBOOT-INSTALL.template.txt').read_text()
    text = template.format(factory_crc32=report['factory_crc32'],
                           factory_sha256=factory['sha256'],
                           factory_bytes=factory['bytes'], factory_hex=f"{factory['bytes']:x}")
    path = OUT / 'STOCK-UBOOT-INSTALL.txt'
    path.write_text(text)
    return dict(bytes=path.stat().st_size, sha256=hashlib.sha256(path.read_bytes()).hexdigest(),
                template_sha256=hashlib.sha256(template.encode()).hexdigest())


if __name__=='__main__':
    report=inspect()
    if report['status'] == 'PASS':
        report['installation_instructions'] = write_stock_instructions(report)
    else:
        (OUT / 'STOCK-UBOOT-INSTALL.txt').unlink(missing_ok=True)
    (OUT/'package-check.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps(report,indent=2));raise SystemExit(report['status']!='PASS')
