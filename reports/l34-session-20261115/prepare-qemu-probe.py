"""Prepare the Malta probe from the driver sources used in this build."""

import argparse
import hashlib
import json
from pathlib import Path
import re


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path, help='prepared OpenWrt tree')
    parser.add_argument('output', type=Path, help='new module directory')
    args = parser.parse_args()

    report = Path(__file__).resolve().parent
    ethernet = args.source / 'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek'
    gpon = args.source / 'target/linux/gpon-common/files-6.18/drivers/net/gpon'
    header = (ethernet / 'rtl9602c_l34.h').read_text()
    names = ('L34_GLB_CFG', 'L34_NETIF_WAN', 'L34_RT_CPU_SLOT_OFF', 'L34_RT_POOL_BASE',
             'L34_ARP_WAN_BASE', 'L34_WORDS_NETIF', 'L34_WORDS_L3ROUTE', 'L34_WORDS_NEXTHOP',
             'L34_WORDS_EXTIP', 'L34_WORDS_PPPOE', 'L34_WORDS_ARP')
    registers = [re.search(r'^#define\s+' + name + r'\s+[^\n]+', header, re.M).group()
                 for name in names]
    start = header.index('enum l34_tbl {')
    registers.append(header[start:header.index('\n};', start) + 3])

    functions = []
    for source, signatures in (
        ('rtl9602c_l34.c', ('int rtl9602c_l34_wan_release(', 'int rtl9602c_l34_quiesce(')),
        ('rtl9602c_l34_tc.c', (
            'static int rtl9602c_l34_close_edge(',
            'static int rtl9602c_l34_retire_edge(',
            'static void rtl9602c_l34_retire_work(',
            'static bool rtl9602c_l34_watches(',
            'static void rtl9602c_l34_schedule_retirement(',
            'static int rtl9602c_l34_inetaddr_event(',
            'static int rtl9602c_l34_netdev_event(',
            'static int rtl9602c_l34_watch_edge(',
        )),
    ):
        text = (ethernet / source).read_text()
        for signature in signatures:
            start = text.index(signature)
            functions.append(text[start:text.index('\n}\n', start) + 3])

    inputs = {
        'gpon_edge.c': (gpon / 'gpon_edge.c').read_bytes(),
        'gpon_edge.h': (gpon / 'gpon_edge.h').read_bytes(),
        'registers.inc': ('\n'.join(registers) + '\n').encode(),
        'production.inc': '\n'.join(functions).encode(),
        'session_probe.c': (report / 'qemu-session-probe.c').read_bytes(),
    }
    recorded = json.loads((report / 'qemu-probe-build.json').read_text())['inputs']
    for name, data in inputs.items():
        facts = {'bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest()}
        if facts != recorded[name]:
            raise SystemExit(f'Probe input does not match the tested build: {name}')

    args.output.mkdir(parents=True)
    for name, data in inputs.items():
        (args.output / name).write_bytes(data)
    (args.output / 'Makefile').write_text(
        'obj-m := hg1_l34_session.o\nhg1_l34_session-y := session_probe.o gpon_edge.o\n')


if __name__ == '__main__':
    main()
