#!/usr/bin/env python3
"""Package validated HG1 payloads for stock-U-Boot migration and sysupgrade."""
from pathlib import Path
import argparse
import hashlib
import io
import json
import tarfile
from check_image import inspect

LAYOUT='hg1-stock-single-v2'
PREFIX='sysupgrade-tenda_hg1'
START=0x76000
ROOT=0x280000
OVERLAY=0x700000
END=0x800000

def package(kernel, rootfs, destination, factory=None):
    report=inspect(kernel,rootfs)
    if report['status'] != 'PASS':
        raise ValueError('Payload verification failed: '+json.dumps(report['checks']))
    k=kernel.read_bytes(); r=rootfs.read_bytes()
    hashes=''.join(hashlib.sha256(data).hexdigest()+'  '+name+'\n'
                   for name,data in (('kernel',k),('root',r)))
    members={'CONTROL':b'BOARD=tenda_hg1\n', 'LAYOUT':(LAYOUT+'\n').encode(),
             'SHA256SUMS':hashes.encode(), 'kernel':k, 'root':r}
    with tarfile.open(destination,'w',format=tarfile.USTAR_FORMAT) as tar:
        for name,data in members.items():
            info=tarfile.TarInfo(PREFIX+'/'+name)
            info.size=len(data); info.mode=0o600; info.mtime=0
            tar.addfile(info,io.BytesIO(data))
    if factory:
        factory_image(kernel, rootfs, factory)
    return report

def factory_image(kernel, rootfs, destination):
    report=inspect(kernel,rootfs)
    if report['status'] != 'PASS': raise ValueError('Invalid factory payload')
    k=kernel.read_bytes(); r=rootfs.read_bytes()
    image=bytearray(b'\xff'*(END-START))
    image[:len(k)]=k; image[ROOT-START:ROOT-START+len(r)]=r
    image[OVERLAY-START:OVERLAY-START+4]=bytes.fromhex('deadc0de')
    destination.write_bytes(image)

if __name__=='__main__':
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--kernel',type=Path,required=True)
    ap.add_argument('--rootfs',type=Path,required=True)
    ap.add_argument('--output',type=Path,required=True)
    ap.add_argument('--factory',type=Path)
    a=ap.parse_args(); package(a.kernel,a.rootfs,a.output,a.factory)
