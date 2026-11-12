#!/usr/bin/env python3
"""Exercise the shipped shell transaction with fault-injected service adapters.

Paths are relocated in the test copy only; no production test backdoor. This
checks rollback/order and generated UCI policy, not netifd or ASIC behavior.
"""
import json
import os
import re
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'package/utils/tenda-hg1-port-policy/files/hg1-network'
ADAPTER = r'''#!/usr/bin/python3
import json, os, sys
from pathlib import Path
r=Path(os.environ['POLICY_FIXTURE']); p=r/'state.json'; s=json.loads(p.read_text())
name=Path(sys.argv[0]).name; a=sys.argv[1:]
if a and a[0]=='-q':a=a[1:]
key=name+':'+(' '.join(a) if name!='logger' else 'log')
s['events'].append(key); s['calls'][key]=s['calls'].get(key,0)+1
failure=key+':'+str(s['calls'][key]) in s['failures']
def save():p.write_text(json.dumps(s))
if failure:save();sys.exit(1)
if name=='uci':
 if a[0]=='get':
  if a[1] not in s['uci']:save();sys.exit(1)
  print(s['uci'][a[1]])
 elif a[0]=='batch':
  policy=sys.stdin.read();s['policy']=policy
  for pkg in ('network','firewall','dhcp'):
   (r/'etc/config'/pkg).write_text(policy)
 elif a[0]!='revert':save();sys.exit(2)
elif name=='nft':
 guard=r/'guard'
 if a[:2]==['list','table']:
  if not guard.exists():save();sys.exit(1)
  print(guard.read_text(),end='')
 elif a[:2]==['delete','table']:guard.unlink()
 elif a[0]=='-f':
  text=sys.stdin.read() if a[1]=='-' else Path(a[1]).read_text()
  if 'delete table' in text and guard.exists():guard.unlink()
  text='\n'.join(line for line in text.splitlines() if not line.startswith('delete table'))+'\n'
  if 'add rule' in text:guard.write_text('table bridge hg1_guard { new input drop; }\n')
  elif 'table bridge' in text:
   guard.write_text(text[text.index('table bridge'):])
elif name=='network':s['running']=a[0]=='start'
save()
'''

class PolicyTransaction(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory(prefix='hg1-policy-')
        self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name)
        for d in ('etc/config','etc/init.d','tmp/sysinfo','sys/module/rtl9602c_eth/parameters','var/lock','bin'):
            (self.root/d).mkdir(parents=True,exist_ok=True)
        self.initial={p:'old '+p+'\n' for p in ('network','firewall','dhcp')}
        for p,v in self.initial.items():(self.root/'etc/config'/p).write_text(v)
        (self.root/'tmp/sysinfo/board_name').write_text('tenda,hg1\n')
        self.param=self.root/'sys/module/rtl9602c_eth/parameters/hg1_vlan_passthrough'
        self.param.write_text('0\n')
        self.state={'uci':{'hg1.main.mode':'passthrough','hg1.main.acceleration':'hardware',
                           'hg1.main.ipv6':'auto','network.wan.proto':'pppoe'},
                    'calls':{},'events':[],'failures':[],'running':True}
        for command in ('uci','nft','logger','network','firewall','dnsmasq','odhcpd'):
            d='etc/init.d' if command in ('network','firewall','dnsmasq','odhcpd') else 'bin'
            p=self.root/d/command;p.write_text(ADAPTER);p.chmod(0o755)
        self.script=self.root/'policy.sh'
        source=SOURCE.read_text()
        source=re.sub(r'/sys/module/|/tmp/|/etc/config/|/etc/init.d/|/var/lock',
                      lambda m: str(self.root)+m[0],source)
        self.script.write_text(source)

    def run_policy(self,action='apply'):
        (self.root/'state.json').write_text(json.dumps(self.state))
        r=subprocess.run(['sh',str(self.script),action],text=True,capture_output=True,
             env=dict(os.environ,PATH=str(self.root/'bin')+':/usr/bin:/bin',POLICY_FIXTURE=str(self.root)))
        self.state=json.loads((self.root/'state.json').read_text())
        return r

    def assert_restored(self,old='0',guard=None):
        for p,v in self.initial.items():self.assertEqual((self.root/'etc/config'/p).read_text(),v)
        self.assertEqual(self.param.read_text().strip(),old)
        g=self.root/'guard'
        self.assertEqual(g.read_text() if g.exists() else None,guard)
        self.assertTrue(self.state['running'])

    def test_passthrough_applies_guard_before_network_and_disables_routing(self):
        r=self.run_policy();self.assertEqual(r.returncode,0,r.stderr)
        self.assertEqual(self.param.read_text().strip(),'1')
        self.assertTrue((self.root/'guard').exists())
        events=self.state['events']
        self.assertLess(events.index('nft:-f -'),events.index('network:start'))
        for v in ('set network.wan.auto=0','set dhcp.lan.ignore=1',
                  'set firewall.@defaults[0].flow_offloading_hw=0',
                  'add_list network.hg1_bridge.ports=gpon0'):
            self.assertIn(v,self.state['policy'])

    def test_router_removes_guard_and_can_enable_software(self):
        self.param.write_text('1\n');(self.root/'guard').write_text('table bridge hg1_guard { old; }\n')
        self.state['uci'].update({'hg1.main.mode':'router','hg1.main.acceleration':'software'})
        r=self.run_policy();self.assertEqual(r.returncode,0,r.stderr)
        self.assertEqual(self.param.read_text().strip(),'0')
        self.assertFalse((self.root/'guard').exists())
        for v in ('set network.wan.auto=1','set dhcp.lan.ignore=0',
                  'set firewall.@defaults[0].flow_offloading=1',
                  'set firewall.@defaults[0].flow_offloading_hw=0'):
            self.assertIn(v,self.state['policy'])

    def test_early_and_late_failures_restore_all_active_state(self):
        for failure in ('uci:batch:1','nft:-f -:1','network:start:1',
                        'firewall:reload:1','dnsmasq:restart:1','odhcpd:restart:1'):
            with self.subTest(failure=failure):
                self.state['failures']=[failure];self.state['calls']={};self.state['events']=[]
                r=self.run_policy();self.assertNotEqual(r.returncode,0)
                self.assert_restored()

    def test_failed_router_change_restores_previous_guard(self):
        old='table bridge hg1_guard { original input drop; }\n'
        (self.root/'guard').write_text(old);self.param.write_text('1\n')
        self.state['uci']['hg1.main.mode']='router'
        self.state['failures']=['odhcpd:restart:1']
        self.assertNotEqual(self.run_policy().returncode,0)
        self.assert_restored('1',old)

    def test_failed_rollback_leaves_network_stopped(self):
        self.state['failures']=['firewall:reload:1','firewall:reload:2']
        self.assertNotEqual(self.run_policy().returncode,0)
        self.assertFalse(self.state['running'])
        self.assertEqual(self.state['events'][-2:],[ 'network:stop','logger:log'])

    def test_boot_does_not_start_services(self):
        self.state['running']=False
        r=self.run_policy('boot');self.assertEqual(r.returncode,0,r.stderr)
        self.assertFalse(self.state['running'])
        self.assertFalse(any(x.startswith('network:') for x in self.state['events']))

    def test_invalid_policy_cannot_interrupt_active_network(self):
        self.state['uci'].update({'hg1.main.mode':'router','hg1.main.ipv6':'invalid'})
        self.assertNotEqual(self.run_policy().returncode,0)
        self.assertTrue(self.state['running'])
        self.assertFalse(any(x.startswith('network:') for x in self.state['events']))
        self.assert_restored()

    def test_ipoe_ipv6_and_explicit_disable(self):
        self.state['uci'].update({'hg1.main.mode':'router','network.wan.proto':'dhcp'})
        r=self.run_policy('plan');self.assertEqual(r.returncode,0,r.stderr)
        self.assertIn('set network.wan6.auto=1',r.stdout)
        self.state['uci']['hg1.main.ipv6']='0'
        r=self.run_policy('plan');self.assertEqual(r.returncode,0,r.stderr)
        self.assertIn('set network.wan6.auto=0',r.stdout)
        self.assertIn('set dhcp.lan.ra=disabled',r.stdout)
        self.assertIn('set dhcp.lan.dhcpv6=disabled',r.stdout)

    def test_plan_has_no_mutations(self):
        r=self.run_policy('plan');self.assertEqual(r.returncode,0,r.stderr)
        self.assertIn('set network.hg1_bridge.vlan_filtering=0',r.stdout)
        self.assert_restored()

if __name__=='__main__':unittest.main(verbosity=2)
