#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
'''Exercise actual FIB, VLAN and bridge state in disposable namespaces.'''
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

script = Path(__file__).resolve()
if '--child' not in sys.argv:
    subprocess.run(['unshare', '--net', '--mount', '--propagation', 'private',
                    sys.executable, str(script), '--child'], check=True)
    sys.exit(0)

def run(*args):
    subprocess.run(args, check=True)

run('mount', '-t', 'sysfs', 'sysfs', '/sys')
run('ip', 'link', 'add', 'gpon0', 'type', 'dummy')
run('ip', 'link', 'add', 'lan0', 'type', 'dummy')
run('ip', 'link', 'add', 'br-svc', 'type', 'bridge')
run('ip', 'link', 'add', 'ppp-test', 'type', 'dummy')
for dev in ('gpon0','lan0','br-svc','ppp-test'):
    run('ip', 'link', 'set', dev, 'up')
for name, vid, proto, lower in [('wan100',100,'802.1Q','gpon0'), ('wan200',200,'802.1Q','gpon0'),
                                 ('iptv300',300,'802.1Q','gpon0'), ('stack',500,'802.1Q','wan100'),
                                 ('stag',600,'802.1ad','gpon0')]:
    run('ip', 'link', 'add', 'link', lower, 'name', name, 'type', 'vlan',
        'protocol', proto, 'id', str(vid))
    run('ip', 'link', 'set', name, 'up')
run('ip', 'link', 'set', 'iptv300', 'master', 'br-svc')
run('ip', 'addr', 'add', '192.0.2.1/24', 'dev', 'lan0')
Path('/proc/sys/net/ipv4/ip_forward').write_text('1')
for i, dev in enumerate(('ppp-test', 'wan200', 'iptv300', 'stack', 'stag'), 1):
    run('ip', 'route', 'add', f'198.51.100.{i}/32', 'dev', dev)

with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    # Only netifd's status response and jsonfilter are substituted.
    # All iproute2 queries and sysfs links are real in this namespace.
    (tmp/'ubus').write_text('#!/bin/sh\nprintf "%s" "$TEST_NETIFD"\n')
    (tmp/'jsonfilter').write_text('''#!/usr/bin/env python3
import json,sys
v=json.load(sys.stdin)[sys.argv[2][2:]]
print(str(v).lower() if type(v) is bool else v)
''')
    for binary in ('ubus','jsonfilter'):
        (tmp/binary).chmod(0o755)
    def check(upper,l3,proto,destination,expect,up=True):
        env=dict(os.environ, PATH=f'{tmp}:{os.environ["PATH"]}',
                 TEST_NETIFD=json.dumps(dict(up=up,proto=proto,device=upper,l3_device=l3)))
        p=subprocess.run([str(script.with_name('query_routed_upstream.sh')), '--vid-only', 'wan',
                          'lan0','192.0.2.2',f'198.51.100.{destination}'],env=env,
                         capture_output=True,text=True)
        assert (p.returncode==0)==(expect is not None),(p.returncode,p.stderr,p.stdout)
        if expect is not None:
            assert p.stdout.strip()==str(expect),(p.stdout,expect)
    check('wan100','ppp-test','pppoe',1,100)
    check('wan200','wan200','static',2,200)
    check('wan200','wan200','dhcp',2,200)
    check('iptv300','iptv300','static',3,None)
    check('wan100','ppp-test','pppoe',2,None)
    check('stack','stack','static',4,None)
    check('stag','stag','static',5,None)
    check('wan100','ppp-test','pppoe_half',1,None)
    check('wan100','ppp-test','pppoe',1,None,False)
print('direct PPPoE/IPoE and bridge, route, stacked-tag, S-tag, half-bridge and down exclusions passed')
