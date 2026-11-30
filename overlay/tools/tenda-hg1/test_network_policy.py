#!/usr/bin/env python3
"""Exercise the shipped shell transaction with fault-injected service adapters.

Paths are relocated in the test copy only; no production test backdoor. This
checks rollback/order and generated UCI policy, not netifd or ASIC behavior.
"""
import fcntl
import json
import os
import re
from pathlib import Path
import subprocess
import tempfile
import unittest

from wan_device_fixture import wan_reader

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'package/utils/tenda-hg1-port-policy/files/hg1-network'
HALF_BRIDGE = SOURCE.with_name('hg1-half-bridge')
MODE = SOURCE.with_name('hg1-network.sh')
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
  for line in policy.splitlines():
   if line.startswith('set '):
    k,v=line[4:].split('=',1);s['uci'][k]=v
   if line.startswith('delete '):
    name=line[7:]
    s['uci']={k:v for k,v in s['uci'].items() if k!=name and not k.startswith(name+'.')}
  for pkg in ('network','firewall','dhcp','hg1'):
   (r/'etc/config'/pkg).write_text(policy)
 elif a[0]=='set':
  k,v=a[1].split('=',1);s['uci'][k]=v
 elif a[0]=='delete':
  if a[1] not in s['uci']:save();sys.exit(1)
  del s['uci'][a[1]]
 elif a[0] not in ('revert','commit'):save();sys.exit(2)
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
elif name=='hg1-vlan':
 if a[0]=='count':print(s.get('vlan_count',0))
 elif a[0]=='bridges':print(s.get('bridge_count',0))
 elif a[0]=='render':print(s.get('vlan_plan',''),end='')
 elif a[0]=='snapshot':Path(a[1]).write_text('previous vlan batch\n')
elif name=='network':s['running']=a[0]=='start'
elif name=='wan-param':
 if s.get('wan_param_busy'):save();sys.exit(1)
 Path(a[1]).write_text(a[0]+'\n')
elif name=='ip':
 if a[:3]==['-d','-o','link']:
  print(s.get('link_details', {}).get(a[-1], '7: gpon0.20@gpon0: <UP> vlan protocol 802.1Q id 20'))
 elif a[:3]==['link','delete','dev']:
  (r/'sys/class/net'/a[3]/'iflink').unlink()
 else:save();sys.exit(2)
save()
'''

class PolicyTransaction(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory(prefix='hg1-policy-')
        self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name)
        for d in ('etc/config','etc/init.d','tmp/sysinfo','proc','sys/module/rtl9602c_eth/parameters','var/lock','var/run','bin','usr/sbin'):
            (self.root/d).mkdir(parents=True,exist_ok=True)
        self.initial={p:'old '+p+'\n' for p in ('network','firewall','dhcp','hg1')}
        for p,v in self.initial.items():(self.root/'etc/config'/p).write_text(v)
        (self.root/'tmp/sysinfo/board_name').write_text('tenda,hg1\n')
        self.param=self.root/'sys/module/rtl9602c_eth/parameters/hg1_vlan_passthrough'
        self.param.write_text('0\n')
        self.endpoint_parameter()
        self.state={'uci':{'hg1.main.mode':'passthrough','hg1.main.acceleration':'hardware',
                           'hg1.main.ipv6':'auto','network.wan.proto':'pppoe'},
                    'calls':{},'events':[],'failures':[],'running':True}
        for command in ('uci','nft','logger','ip','hg1-vlan','network','firewall','dnsmasq','odhcpd','wan-param'):
            d='etc/init.d' if command in ('network','firewall','dnsmasq','odhcpd') else 'bin'
            p=self.root/d/command;p.write_text(ADAPTER);p.chmod(0o755)
        self.script=self.root/'policy.sh'
        source=SOURCE.read_text().replace('/lib/functions/hg1-network.sh', str(MODE))
        source=re.sub(r'/sys/module/|/sys/class/net/|/proc/gpon_health|/proc/hg1_optics|/tmp/|/etc/config/|/etc/init.d/|/var/lock|/var/run/',
                      lambda m: str(self.root)+m[0],source)
        # The optical driver rejects identity writes while active, even for
        # an identical value. Keep writable mode so the shell probes sysfs.
        for value in ('wan_vid', 'old_vid'):
            source = source.replace(f'''printf '%s\\n' "${value}" > "$wan_param"''',
                                    f'''wan-param "${value}" "$wan_param"''')
        helper=self.root/'usr/sbin/hg1-half-bridge'
        source=source.replace('/usr/sbin/hg1-half-bridge',str(helper))
        helper.write_text('#!/bin/sh\ncase "$1" in validate) exec sh "$0.real" validate ;; '
                          'sync|stop) logger "half-bridge $1" ;; *) exit 2 ;; esac\n')
        helper.chmod(0o755)
        Path(str(helper)+'.real').write_text(HALF_BRIDGE.read_text().replace('/lib/functions/hg1-network.sh', str(MODE)))
        reader = wan_reader(self.root, ROOT)
        self.script.write_text(source.replace('/usr/libexec/hg1-wan-device.uc', str(reader)))

    def run_policy(self,action='apply'):
        (self.root/'state.json').write_text(json.dumps(self.state))
        r=subprocess.run(['sh',str(self.script),action],text=True,capture_output=True,
             env=dict(os.environ,PATH=str(self.root/'bin')+':/usr/bin:/bin',POLICY_FIXTURE=str(self.root)))
        self.state=json.loads((self.root/'state.json').read_text())
        return r

    def test_translation_forces_cpu_and_tag_preservation_in_router_mode(self):
        self.state['uci']['hg1.main.mode']='router'
        self.state['vlan_count']=2
        r=self.run_policy('plan');self.assertEqual(r.returncode,0,r.stderr)
        self.assertIn('flow_offloading=0',r.stdout)
        self.assertIn('flow_offloading_hw=0',r.stdout)
        self.assertNotIn('add_list network.hg1_bridge.ports=gpon0',r.stdout)
        r=self.run_policy();self.assertEqual(r.returncode,0,r.stderr)
        self.assertEqual(self.param.read_text().strip(),'1')
    def test_pppoe_software_flowtable_include_follows_routing_policy(self):
        self.state['uci'].update({'hg1.main.mode': 'router', 'network.wan.proto': 'pppoe',
                                  'hg1.main.acceleration': 'software'})
        include = 'firewall.hg1_pppoe_flowtable'
        plan = self.run_policy('plan')
        self.assertEqual(plan.returncode, 0, plan.stderr)
        self.assertIn(f'set {include}.type=script', plan.stdout)
        self.state['uci'][include] = 'include'
        for proto, acceleration in [('dhcp', 'software'), ('pppoe', 'off')]:
            with self.subTest(proto=proto, acceleration=acceleration):
                self.state['uci'].update({'network.wan.proto': proto,
                                          'hg1.main.acceleration': acceleration})
                plan = self.run_policy('plan')
                self.assertEqual(plan.returncode, 0, plan.stderr)
                self.assertIn('delete ' + include, plan.stdout)

    def test_direct_bridging_keeps_automatic_treatment_and_excludes_hardware_offload(self):
        self.state['uci'].update({'hg1.main.mode':'router','hg1.main.acceleration':'hardware',
                                  'hg1.main.omci_policy':'manual'})
        self.state['bridge_count']=1
        result=self.run_policy()
        self.assertEqual(result.returncode,0,result.stderr)
        status=json.loads((self.root/'var/run/hg1-network-status.json').read_text())
        self.assertEqual(status['bridged_vlans'],1)
        self.assertEqual(status['hardware_offload'],0)
        self.state['uci']['hg1.main.omci_policy']='auto'
        result=self.run_policy()
        self.assertEqual(result.returncode,0,result.stderr)
        self.assertEqual(self.param.read_text().strip(),'0')

    def test_direct_bridge_conflict_never_stops_the_running_network(self):
        self.state['uci']['hg1.main.mode']='router'
        self.state['failures']=['hg1-vlan:bridges:1']
        result=self.run_policy()
        self.assertNotEqual(result.returncode,0)
        self.assertIn('invalid direct bridge configuration',result.stderr)
        self.assertNotIn('network:stop',self.state['events'])

    def test_invalid_translation_does_not_stop_network(self):
        self.state['failures']=['hg1-vlan:count:1']
        r=self.run_policy();self.assertNotEqual(r.returncode,0)
        self.assertNotIn('network:stop',self.state['events'])

    def endpoint_parameter(self, value='0'):
        path=self.root/'sys/module/luna_gpon/parameters/hg1_packet_uni'
        path.parent.mkdir(parents=True,exist_ok=True)
        path.write_text(value+'\n')
        return path

    def test_active_optics_does_not_block_unchanged_service_vlan(self):
        parameter = self.endpoint_parameter().with_name('onu_wan_vlan')
        parameter.write_text('20\n')
        self.state['uci'].update({'hg1.main.mode': 'router', 'gpon.identity.service_vlan': '0020'})
        self.state['wan_param_busy'] = True
        result = self.run_policy()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(self.state['running'])
        self.assertFalse(any(event.startswith('wan-param:') for event in self.state['events']))
        self.assertEqual(parameter.read_text(), '20\n')

    def test_active_optics_refusal_restores_running_network(self):
        parameter = self.endpoint_parameter().with_name('onu_wan_vlan')
        parameter.write_text('20\n')
        self.state['uci'].update({'hg1.main.mode': 'router', 'gpon.identity.service_vlan': '0080'})
        self.state['wan_param_busy'] = True
        result = self.run_policy()
        self.assertNotEqual(result.returncode, 0)
        self.assertTrue(self.state['running'])
        writes = [event for event in self.state['events'] if event.startswith('wan-param:')]
        self.assertEqual(writes, [f'wan-param:80 {parameter}'])
        self.assertEqual(parameter.read_text(), '20\n')

    def test_service_vlan_sync_changes_only_the_live_selection(self):
        parameter = self.endpoint_parameter().with_name('onu_wan_vlan')
        parameter.write_text('20\n')
        (self.root/'proc/hg1_optics').write_text('{"running":1}')
        self.state['uci'].update({'hg1.main.mode': 'router', 'gpon.identity.service_vlan': '0080'})
        # The local GEM hint does not depend on rendering unrelated rules.
        self.state['failures'] = ['hg1-vlan:count:1']
        result = self.run_policy('sync-service-vlan')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(parameter.read_text(), '80\n')
        self.assertEqual(self.state['events'], ['uci:get hg1.main.mode', 'uci:get network.wan.proto', 'uci:get gpon.identity.service_vlan',
                                               f'wan-param:80 {parameter}'])
        self.assertTrue(self.state['running'])
        self.assertFalse((self.root/'var/run/hg1-network-status.json').exists())

    def test_service_vlan_sync_equal_values_do_not_probe_a_stopped_or_older_driver(self):
        parameter = self.endpoint_parameter().with_name('onu_wan_vlan')
        parameter.write_text('20\n')
        self.state['uci'].update({'hg1.main.mode': 'router', 'gpon.identity.service_vlan': '0020'})
        self.state['wan_param_busy'] = True
        result = self.run_policy('sync-service-vlan')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(any(event.startswith('wan-param:') for event in self.state['events']))

    def test_service_vlan_sync_preserves_the_value_after_a_refusal(self):
        parameter = self.endpoint_parameter().with_name('onu_wan_vlan')
        parameter.write_text('20\n')
        self.state['uci'].update({'hg1.main.mode': 'router', 'gpon.identity.service_vlan': '80'})
        runtime = self.root/'proc/hg1_optics'
        for running in (0, 1):
            runtime.write_text(json.dumps({'running': running}, separators=(',', ':')))
            self.state['events'] = []
            self.state['wan_param_busy'] = running == 1
            with self.subTest(running=running):
                result = self.run_policy('sync-service-vlan')
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(parameter.read_text(), '20\n')
                writes = [event for event in self.state['events'] if event.startswith('wan-param:')]
                self.assertEqual(writes, [f'wan-param:80 {parameter}'] if running else [])
                self.assertNotIn('network:stop', self.state['events'])

    def test_service_vlan_sync_regular_auto_and_passthrough_resolution(self):
        parameter = self.endpoint_parameter().with_name('onu_wan_vlan')
        parameter.write_text('80\n')
        (self.root/'proc/hg1_optics').write_text('{"running":1}')
        self.state['uci'].update({'hg1.main.mode': 'router', 'network.wan.device': 'gpon0.0020'})
        self.assertEqual(self.run_policy('sync-service-vlan').returncode, 0)
        self.assertEqual(parameter.read_text(), '20\n')
        self.state['uci'].update({'hg1.main.mode': 'passthrough', 'gpon.identity.service_vlan': '80'})
        self.assertEqual(self.run_policy('sync-service-vlan').returncode, 0)
        self.assertEqual(parameter.read_text(), '0\n')

    def test_service_vlan_resolution_waits_for_the_network_transaction_lock(self):
        parameter = self.endpoint_parameter().with_name('onu_wan_vlan')
        parameter.write_text('20\n')
        (self.root/'proc/hg1_optics').write_text('{"running":1}')
        self.state['uci'].update({'hg1.main.mode': 'router', 'gpon.identity.service_vlan': '80'})
        state = self.root/'state.json'
        state.write_text(json.dumps(self.state))
        with (self.root/'var/lock/hg1-network.lock').open('w') as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            child = subprocess.Popen(['sh', str(self.script), 'sync-service-vlan'], text=True,
                stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                env=dict(os.environ, PATH=str(self.root/'bin')+':/usr/bin:/bin', POLICY_FIXTURE=str(self.root)))
            try:
                with self.assertRaises(subprocess.TimeoutExpired):
                    child.communicate(timeout=0.2)
                self.assertEqual(json.loads(state.read_text())['events'], [])
                self.state['uci']['gpon.identity.service_vlan'] = '100'
                state.write_text(json.dumps(self.state))
            finally:
                fcntl.flock(lock, fcntl.LOCK_UN)
                _, error = child.communicate(timeout=5)
        self.assertEqual(child.returncode, 0, error)
        self.assertEqual(parameter.read_text(), '100\n')

    def test_late_failure_restores_a_changed_service_vlan(self):
        parameter = self.endpoint_parameter().with_name('onu_wan_vlan')
        parameter.write_text('20\n')
        self.state['uci'].update({'hg1.main.mode': 'router', 'gpon.identity.service_vlan': '0080'})
        self.state['failures'] = ['firewall:reload:1']
        result = self.run_policy()
        self.assertNotEqual(result.returncode, 0)
        self.assertTrue(self.state['running'])
        writes = [event for event in self.state['events'] if event.startswith('wan-param:')]
        self.assertEqual(writes, [f'wan-param:80 {parameter}', f'wan-param:20 {parameter}'])
        self.assertEqual(parameter.read_text(), '20\n')

    def test_automatic_and_manual_policy_apply_endpoint_and_offload_boundary(self):
        endpoint=self.endpoint_parameter()
        self.state['uci'].update({'hg1.main.mode':'router','hg1.main.acceleration':'hardware'})
        for policy,uni,transparent,hardware in [('auto','329','0',0),('manual','11','1',0),('auto','0','0',0)]:
            with self.subTest(policy=policy,uni=uni):
                self.state['uci'].update({'hg1.main.omci_policy':policy,'hg1.main.omci_endpoint':uni})
                result=self.run_policy()
                self.assertEqual(result.returncode,0,result.stderr)
                self.assertEqual(endpoint.read_text().strip(),uni)
                self.assertEqual(self.param.read_text().strip(),transparent)
                applied=json.loads((self.root/'var/run/hg1-network-status.json').read_text())
                self.assertEqual(applied['omci_policy'],policy)
                self.assertEqual(applied['omci_endpoint'],int(uni))
                self.assertEqual(applied['hardware_offload'],hardware)
                self.assertEqual(applied['software_offload'],1)
                self.assertIn('set firewall.@defaults[0].flow_offloading_hw='+str(hardware),self.state['policy'])

    def test_hardware_fallback_matrix_and_global_firewall_defaults(self):
        uci = self.state['uci']
        uci.update({'hg1.main.mode': 'router', 'hg1.main.acceleration': 'hardware',
                    'network.wan.device': 'gpon0.20', 'firewall.voice': 'zone',
                    'firewall.voice.input': 'REJECT', 'firewall.iptv': 'zone',
                    'firewall.iptv.forward': 'REJECT'})
        capability = self.param.with_name('hg1_l34_ingress_isolated')
        capability.write_text('N\n')
        self.param.with_name('hg1_datapath_mode').write_text('managed\n')
        cases = [
            ('router', 'auto', '329', 0, 0, 'omci', 1),
            ('router', 'manual', '65535', 0, 0, 'endpoint', 1),
            ('router', 'auto', '329', 1, 0, 'bridge', 1),
            ('router', 'manual', '329', 0, 1, 'translation', 0),
            ('router', 'manual', '329', 0, 0, 'gem', 1),
            ('passthrough', 'manual', '329', 0, 0, 'mode', 0),
        ]
        for mode, policy, endpoint, bridges, rules, reason, sw in cases:
            with self.subTest(mode=mode, reason=reason):
                uci = self.state['uci']
                uci.update({'hg1.main.mode': mode, 'hg1.main.omci_policy': policy,
                            'hg1.main.omci_endpoint': endpoint})
                self.state.update(bridge_count=bridges, vlan_count=rules)
                apply = self.run_policy()
                self.assertEqual(apply.returncode, 0, apply.stderr)
                result = self.run_policy('status')
                self.assertEqual(result.returncode, 0, result.stderr)
                fields = dict(line.split('=', 1) for line in result.stdout.splitlines())
                receipt = json.loads(fields['last_applied_policy'])
                self.assertEqual((fields['policy_source'], fields['acceleration_requested'],
                                  fields['hardware_fallback'], fields['asic_traffic']),
                                 ('configured', 'hardware', reason, 'unverified'))
                self.assertEqual((receipt['acceleration_requested'], receipt['hardware_fallback'],
                                  receipt['software_offload'], receipt['hardware_offload']),
                                 ('hardware', reason, sw, 0))
                self.assertEqual(self.state['uci']['firewall.@defaults[0].flow_offloading'], str(sw))
                self.assertEqual(self.state['uci']['firewall.@defaults[0].flow_offloading_hw'], '0')
                self.assertEqual(self.state['uci']['firewall.voice.input'], 'REJECT')
                self.assertEqual(self.state['uci']['firewall.iptv.forward'], 'REJECT')
                self.assertNotIn('set firewall.voice.', self.state['policy'])
                self.assertNotIn('set firewall.iptv.', self.state['policy'])

    def test_status_distinguishes_saved_choice_from_older_applied_receipt(self):
        self.state['uci'].update({'hg1.main.mode': 'router', 'hg1.main.acceleration': 'hardware'})
        path = self.root/'var/run/hg1-network-status.json'
        old = {'schema': 1, 'mode': 'router', 'software_offload': 0, 'hardware_offload': 0}
        for previous in (None, old):
            with self.subTest(previous=previous):
                if previous is not None:
                    path.write_text(json.dumps(previous) + '\n')
                result = self.run_policy('status')
                self.assertEqual(result.returncode, 0, result.stderr)
                fields = dict(line.split('=', 1) for line in result.stdout.splitlines())
                self.assertEqual(fields['acceleration_requested'], 'hardware')
                self.assertEqual(fields['flow_offloading'], '1')
                self.assertEqual(fields['hardware_fallback'], 'omci')
                if previous is None:
                    self.assertEqual(fields['last_applied_policy'], 'unavailable')
                else:
                    self.assertEqual(json.loads(fields['last_applied_policy']), previous)

    def test_legacy_driver_keeps_hardware_request_on_software(self):
        self.state['uci'].update({'hg1.main.mode':'router', 'hg1.main.omci_policy':'manual',
                                  'network.wan.device':'gpon0.20'})
        result = self.run_policy()
        self.assertEqual(result.returncode, 0, result.stderr)
        policy = json.loads((self.root/'var/run/hg1-network-status.json').read_text())
        self.assertEqual((policy['software_offload'], policy['hardware_offload'], policy['hardware_fallback']),
                         (1, 0, 'driver'))
        self.assertEqual(self.param.read_text().strip(), '1')

    def test_explicit_driver_mode_reserves_hardware_for_representable_wan(self):
        mode = self.param.with_name('hg1_datapath_mode')
        mode.write_text('managed\n')
        self.param.with_name('hg1_l34_ingress_isolated').write_text('Y\n')
        self.state['uci'].update({'hg1.main.mode':'router', 'hg1.main.omci_policy':'manual',
                                  'network.tag':'device', 'network.tag.type':'8021ad', 'network.tag.name':'s400',
                                  'network.tag.vid':'400', 'network.tag.ifname':'gpon0'})
        cases = [('gpon0', 'manual', 1), ('gpon0.20', 'manual', 1), ('s400.20', 'passthrough', 0),
                 ('s400', 'passthrough', 0), ('gpon0.0', 'passthrough', 0), ('eth0.20', 'passthrough', 0)]
        for device, expected, hardware in cases:
            with self.subTest(device=device):
                self.state['uci']['network.wan.device'] = device
                result = self.run_policy()
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(mode.read_text().strip(), expected)
                policy = json.loads((self.root/'var/run/hg1-network-status.json').read_text())
                self.assertEqual(policy['hardware_offload'], hardware)
                self.assertEqual(policy['software_offload'], 1)
                self.assertEqual(policy['hardware_fallback'], '' if hardware else 'wan')

    def test_unproven_downstream_service_uses_software(self):
        mode = self.param.with_name('hg1_datapath_mode')
        mode.write_text('managed\n')
        self.state['uci'].update({'hg1.main.mode': 'router', 'hg1.main.omci_policy': 'manual',
                                  'network.wan.device': 'gpon0.20'})
        capability = self.param.with_name('hg1_l34_ingress_isolated')
        for answer in (None, 'N', 'invalid'):
            with self.subTest(answer=answer):
                if answer is not None:
                    capability.write_text(answer + '\n')
                result = self.run_policy()
                self.assertEqual(result.returncode, 0, result.stderr)
                policy = json.loads((self.root/'var/run/hg1-network-status.json').read_text())
                self.assertEqual((policy['software_offload'], policy['hardware_offload'],
                                  policy['hardware_fallback']), (1, 0, 'gem'))
                self.assertEqual(mode.read_text().strip(), 'manual')

    def test_manual_vlan_100_uses_routing_masks_for_pppoe_and_half_bridge(self):
        mode = self.param.with_name('hg1_datapath_mode')
        mode.write_text('managed\n')
        vid = self.endpoint_parameter().with_name('onu_wan_vlan')
        vid.write_text('0\n')
        self.state['uci'].update({'hg1.main.mode': 'router', 'hg1.main.omci_policy': 'manual',
                                  'network.wan.device': 'gpon0.100', 'network.wan.ipv6': '0',
                                  'network.wan.half_bridge_mac': '02:00:00:00:00:12'})
        for proto in ('pppoe', 'pppoe_half'):
            for acceleration in ('off', 'software'):
                with self.subTest(proto=proto, acceleration=acceleration):
                    self.state['uci'].update({'network.wan.proto': proto, 'hg1.main.acceleration': acceleration})
                    result = self.run_policy()
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(mode.read_text().strip(), 'manual')
                    self.assertEqual(vid.read_text().strip(), '100')
                    self.assertEqual(self.state['uci']['firewall.@defaults[0].flow_offloading_hw'], '0')
                    self.assertNotIn('add_list network.hg1_bridge.ports=gpon0', self.state['policy'])

    def test_failed_change_restores_exact_raw_routing_mode(self):
        mode = self.param.with_name('hg1_datapath_mode')
        mode.write_text('manual\n')
        self.state['failures'] = ['firewall:reload:1']
        result = self.run_policy()
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(mode.read_text().strip(), 'manual')
        self.assert_restored()

    def test_failed_endpoint_change_restores_previous_selection(self):
        endpoint=self.endpoint_parameter('11')
        self.state['uci'].update({'hg1.main.mode':'router','hg1.main.omci_endpoint':'329'})
        self.state['failures']=['firewall:reload:1']
        result=self.run_policy()
        self.assertNotEqual(result.returncode,0)
        self.assertEqual(endpoint.read_text().strip(),'11')
        self.assertFalse((self.root/'var/run/hg1-network-status.json').exists())
        self.assert_restored()

    def test_combined_router_requires_driver_support_and_keeps_automatic_treatment(self):
        self.state['uci'].update({'hg1.main.mode':'router','hg1.main.omci_policy':'auto',
                                  'hg1.main.omci_endpoint':'65535','hg1.main.acceleration':'hardware'})
        result=self.run_policy()
        self.assertNotEqual(result.returncode,0)
        self.assertIn('combined routed endpoints require the matching HG1 kernel',result.stderr)
        self.assertNotIn('network:stop',self.state['events'])
        (self.root/'proc/gpon_health').write_text('driver_ready: 1\nhg1_combined_omci: 1\n')
        result=self.run_policy()
        self.assertEqual(result.returncode,0,result.stderr)
        endpoint=self.root/'sys/module/luna_gpon/parameters/hg1_packet_uni'
        self.assertEqual(endpoint.read_text().strip(),'65535')
        self.assertEqual(self.param.read_text().strip(),'0')
        self.assertIn('set firewall.@defaults[0].flow_offloading_hw=0',self.state['policy'])
        self.state['uci']['hg1.main.omci_policy']='manual'
        result=self.run_policy()
        self.assertEqual(result.returncode,0,result.stderr)
        self.assertEqual(self.param.read_text().strip(),'1')
        self.assertIn('set firewall.@defaults[0].flow_offloading_hw=0',self.state['policy'])

    def test_combined_passthrough_selection_preserves_the_router_endpoint(self):
        endpoint=self.endpoint_parameter('329')
        self.state['uci'].update({'hg1.main.mode':'passthrough','hg1.main.omci_endpoint':'329',
                                  'hg1.main.passthrough_endpoint':'65535'})
        result=self.run_policy()
        self.assertEqual(result.returncode,0,result.stderr)
        self.assertEqual(endpoint.read_text().strip(),'65535')
        self.assertEqual(self.state['uci']['hg1.main.omci_endpoint'],'329')
        self.state['uci']['hg1.main.mode']='router'
        result=self.run_policy()
        self.assertEqual(result.returncode,0,result.stderr)
        self.assertEqual(endpoint.read_text().strip(),'329')
        self.assertEqual(self.state['uci']['hg1.main.passthrough_endpoint'],'65535')

    def test_combined_passthrough_requires_the_endpoint_control(self):
        self.endpoint_parameter().unlink()
        self.state['uci'].update({'hg1.main.mode':'passthrough','hg1.main.passthrough_endpoint':'65535'})
        result=self.run_policy()
        self.assertNotEqual(result.returncode,0)
        self.assertIn('combined endpoints require the matching HG1 kernel',result.stderr)
        self.assertFalse(any(event.startswith('network:') for event in self.state['events']))
        self.assert_restored()

    def test_half_download_is_a_wan_opt_in_and_never_enables_generic_flow_offload(self):
        self.state['uci'].update({'hg1.main.mode': 'router', 'network.wan.proto': 'pppoe_half',
                                  'network.wan.half_bridge_mac': '02:00:00:00:00:12',
                                  'hg1.main.acceleration': 'software',
                                  'firewall.hg1_half_forward.chain': 'forward'})
        for setting, enabled in [(None, False), ('0', False), ('1', True), ('true', True)]:
            with self.subTest(setting=setting):
                if setting is not None:
                    self.state['uci']['network.wan.half_bridge_download_offload'] = setting
                plan = self.run_policy('plan')
                self.assertEqual(plan.returncode, 0, plan.stderr)
                self.assertIn('set firewall.@defaults[0].flow_offloading=0', plan.stdout)
                self.assertIn('set firewall.hg1_half_forward.position=ruleset-post', plan.stdout)
                self.assertIn('delete firewall.hg1_half_forward.chain', plan.stdout)
                self.assertEqual('set firewall.hg1_half_download_reload=include' in plan.stdout, enabled)
        self.state['uci']['network.wan.half_bridge_download_offload'] = 'invalid'
        self.assertNotEqual(self.run_policy('plan').returncode, 0)
        self.state['uci'].update({'network.wan.proto': 'pppoe',
                                  'firewall.hg1_half_download_reload': 'include'})
        plan = self.run_policy('plan')
        self.assertEqual(plan.returncode, 0, plan.stderr)
        self.assertIn('delete firewall.hg1_half_download_reload', plan.stdout)
        self.assertIn('set firewall.@defaults[0].flow_offloading=1', plan.stdout)

    def test_half_bridge_retains_router_settings_across_datapath_modes(self):
        self.state['uci'].update({'hg1.main.mode':'half_bridge','hg1.main.half_bridge_mac':'2A:AB:01:02:03:04',
                                  'hg1.main.ipv6':'auto','dhcp.lan.ra':'relay','dhcp.lan.dhcpv6':'hybrid',
                                  'firewall.@zone[1].masq':'1'})
        result=self.run_policy()
        self.assertEqual(result.returncode,0,result.stderr)
        values=self.state['uci']
        for key,expected in {
            'network.wan.auto':'1','network.wan.disabled':'0','network.wan.ipv6':'0',
            'dhcp.lan.ignore':'1','hg1.main.applied_half_bridge_mac':'2a:ab:01:02:03:04',
            'firewall.hg1_half_bridge.position':'table-pre','firewall.hg1_half_srcnat.chain':'srcnat',
            'firewall.hg1_half_dstnat.chain':'dstnat','firewall.@zone[1].masq':'1',
            'firewall.@defaults[0].flow_offloading':'0','firewall.@defaults[0].flow_offloading_hw':'0'
        }.items():
            self.assertEqual(values[key],expected,key)
        self.assertNotIn('add_list network.hg1_bridge.ports=gpon0',self.state['policy'])
        self.assertLess(self.state['events'].index('firewall:reload'),self.state['events'].index('network:start'))
        for mode in ('passthrough','router'):
            self.state['uci']['hg1.main.mode']=mode
            result=self.run_policy()
            self.assertEqual(result.returncode,0,result.stderr)
            self.assertNotIn('firewall.hg1_half_bridge',self.state['uci'])
        values=self.state['uci']
        self.assertEqual(values['dhcp.lan.ra'],'relay')
        self.assertEqual(values['dhcp.lan.dhcpv6'],'hybrid')
        self.assertEqual(values['dhcp.lan.ignore'],'0')
        self.assertEqual(values['network.wan.ipv6'],'auto')
        self.assertEqual(values['firewall.@zone[1].masq'],'1')
        self.assertEqual(values['hg1.main.half_bridge_mac'],'2A:AB:01:02:03:04')
        self.assertNotIn('hg1.main.applied_half_bridge_mac',values)

    def test_invalid_half_bridge_never_stops_network(self):
        for proto,mac in (('dhcp','02:ab:01:02:03:04'),('pppoe','01:ab:01:02:03:04'),
                          ('pppoe','00:00:00:00:00:00'),('pppoe','02:ab:01:02:03:04\ntrailing')):
            with self.subTest(proto=proto,mac=mac):
                self.state['uci'].update({'hg1.main.mode':'half_bridge','hg1.main.half_bridge_mac':mac,
                                          'network.wan.proto':proto})
                result=self.run_policy()
                self.assertNotEqual(result.returncode,0)
                self.assertNotIn('network:stop',self.state['events'])
                self.assert_restored()

    def test_native_half_bridge_retains_credentials_and_ppp_ipv6_when_returning_to_routing(self):
        self.state['uci'].update({'hg1.main.mode': 'router', 'network.wan.proto': 'pppoe_half',
            'network.wan.half_bridge_mac': '02:12:34:56:78:9A', 'network.wan.ipv6': '1',
            'network.wan.username': 'fixture', 'network.wan.password': 'synthetic',
            'network.wan.device': 'gpon0.20', 'dhcp.lan.ra': 'relay'})
        result = self.run_policy()
        self.assertEqual(result.returncode, 0, result.stderr)
        settings = self.state['uci']
        self.assertEqual(settings['hg1.main.mode'], 'router')
        self.assertEqual(settings['hg1.main.applied_half_bridge_mac'], '02:12:34:56:78:9a')
        self.assertEqual(settings['network.hg1_pppoe_link.mtu'], '1500')
        self.assertEqual(settings['network.wan6.disabled'], '1')
        self.assertEqual(settings['network.wan.ipv6'], '1')
        self.assertEqual(settings['dhcp.lan.ignore'], '1')
        settings['network.wan.proto'] = 'pppoe'
        result = self.run_policy()
        self.assertEqual(result.returncode, 0, result.stderr)
        settings = self.state['uci']
        self.assertEqual(settings['network.wan.ipv6'], '1')
        self.assertEqual(settings['network.wan.username'], 'fixture')
        self.assertEqual(settings['network.wan.password'], 'synthetic')
        self.assertEqual(settings['dhcp.lan.ra'], 'relay')
        self.assertNotIn('hg1.main.applied_half_bridge_mac', settings)
        self.assertNotIn('firewall.hg1_half_bridge', settings)

    def test_passthrough_restores_the_wan_startup_flags(self):
        self.state['uci'].update({'hg1.main.mode': 'passthrough', 'network.wan.auto': '0',
                                  'network.wan.disabled': '0', 'network.wan.ipv6': 'auto'})
        result = self.run_policy()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.state['uci']['network.wan.disabled'], '1')
        self.state['uci']['hg1.main.mode'] = 'router'
        result = self.run_policy()
        self.assertEqual(result.returncode, 0, result.stderr)
        settings = self.state['uci']
        self.assertEqual(settings['network.wan.auto'], '0')
        self.assertEqual(settings['network.wan.disabled'], '0')
        self.assertEqual(settings['network.wan.ipv6'], 'auto')
        self.assertNotIn('hg1.passthrough_saved', settings)

    def test_pppoe_wrapper_reuses_the_stock_handler_and_guards_the_managed_wan(self):
        stock = ROOT / 'package/network/services/ppp/files/ppp.sh'
        ppp = self.root / 'ppp.sh'
        ppp.write_text(stock.read_text().replace('[ -x /usr/sbin/pppd ] || exit 0', ':')
                       .replace('/sbin/modprobe -qa slhc ppp_generic pppox pppoe', ':'))
        wrapper = self.root / 'pppoe_half.sh'
        source = (MODE.parent / 'pppoe_half.sh').read_text()
        source = source.replace('[ -x /usr/sbin/pppd ] || exit 0', ':')
        source = re.sub(r'^\. (?:/lib/functions.*|\.\./netifd-proto\.sh)$', ':', source, flags=re.M)
        source = source.replace('/lib/netifd/proto/ppp.sh', str(ppp))
        source = source.replace('/usr/sbin/hg1-half-bridge', str(self.root/'usr/sbin/hg1-half-bridge'))
        wrapper.write_text(source)
        self.state['uci'].update({'hg1.main.mode': 'router', 'network.wan.proto': 'pppoe_half',
            'network.wan.half_bridge_mac': '02:12:34:56:78:9a',
            'hg1.main.applied_half_bridge_mac': '02:12:34:56:78:9a',
            'dhcp.lan.ignore': '1', 'firewall.hg1_half_bridge': 'include'})
        script = r'''
init_proto() { :; }
proto_notify_error() { printf '%s\n' "$2"; }
proto_block_restart() { printf 'blocked %s\n' "$1"; }
json_add_string() { case "$1" in ipv6) ip6="$2" ;; pppname) ppp_if="$2" ;; esac; }
json_get_var() {
    case "$2" in
        ipv6) answer=$ip6 ;;
        pppname) answer=$ppp_if ;;
        username) answer=fixture ;;
        password) answer=synthetic ;;
        *) answer= ;;
    esac
    eval "$1=\$answer"
}
json_get_vars() { for option in "$@"; do json_get_var "$option" "$option"; done; }
proto_run_command() { printf '%s\n' "$@"; }
ip6=auto
ppp_if=
. "$1"
proto_pppoe_half_setup "$2" gpon0.20
'''
        env = dict(os.environ, POLICY_FIXTURE=str(self.root), PATH=f"{self.root/'bin'}:{os.environ['PATH']}")
        def run(section):
            (self.root/'state.json').write_text(json.dumps(self.state))
            return subprocess.run(['sh', '-c', script, 'pppoe-wrapper', str(wrapper), section],
                                  env=env, text=True, capture_output=True, timeout=5)
        result = run('wan')
        self.assertEqual(result.returncode, 0, result.stderr)
        args = result.stdout.splitlines()
        self.assertEqual(args[:2], ['wan', '/usr/sbin/pppd'])
        self.assertEqual(args[args.index('ifname') + 1], 'pppoe-wan')
        self.assertEqual(args[args.index('user') + 1], 'fixture')
        self.assertEqual(args[args.index('password') + 1], 'synthetic')
        self.assertIn('nic-gpon0.20', args)
        self.assertNotIn('+ipv6', args)
        self.assertNotIn('AUTOIPV6=1', args)
        result = run('lan')
        self.assertEqual(result.returncode, 1)
        self.assertEqual(result.stdout.splitlines(), ['INVALID_INTERFACE', 'blocked lan'])
        self.state['uci']['dhcp.lan.ignore'] = '0'
        result = run('wan')
        self.assertEqual(result.returncode, 1)
        self.assertEqual(result.stdout.strip(), 'HALF_BRIDGE_POLICY_PENDING')

    def test_existing_half_bridge_migrates_to_the_wan_protocol(self):
        settings = self.state['uci']
        settings.update({'hg1.main.mode': 'half_bridge', 'hg1.main.half_bridge_mac': '02:12:34:56:78:9A',
                         'network.wan.username': 'fixture', 'network.wan.password': 'synthetic',
                         'network.wan.ipv6': '1', 'network.wan.reqprefix': '56'})
        state = self.root/'state.json'
        state.write_text(json.dumps(self.state))
        migration = (MODE.parent/'11-hg1-pppoe-half').read_text()
        migration = migration.replace('. /lib/functions.sh', "board_name() { printf 'tenda,hg1\\n'; }")
        migration = migration.replace('/usr/sbin/hg1-half-bridge', str(self.root/'usr/sbin/hg1-half-bridge'))
        env = dict(os.environ, POLICY_FIXTURE=str(self.root), PATH=f"{self.root/'bin'}:{os.environ['PATH']}")
        for _ in range(2):
            result = subprocess.run(['sh', '-c', migration], env=env, text=True, capture_output=True, timeout=5)
            self.assertEqual(result.returncode, 0, result.stderr)
        values = json.loads(state.read_text())['uci']
        self.assertEqual(values['hg1.main.mode'], 'router')
        self.assertNotIn('hg1.main.half_bridge_mac', values)
        self.assertEqual(values['network.wan.proto'], 'pppoe_half')
        self.assertEqual(values['network.wan.half_bridge_mac'], '02:12:34:56:78:9a')
        for key in ('username', 'password', 'ipv6', 'reqprefix'):
            self.assertEqual(values['network.wan.'+key], settings['network.wan.'+key])

    def test_invalid_omci_selection_cannot_stop_network(self):
        endpoint=self.endpoint_parameter('11')
        for key,value in [('omci_policy','invalid'),('omci_endpoint','12'),('omci_endpoint','329\n0')]:
            with self.subTest(key=key,value=value):
                self.state['uci'].update({'hg1.main.omci_policy':'auto','hg1.main.omci_endpoint':'0'})
                self.state['uci']['hg1.main.'+key]=value
                self.assertNotEqual(self.run_policy().returncode,0)
                self.assertFalse(any(x.startswith('network:') for x in self.state['events']))
                self.assertEqual(endpoint.read_text().strip(),'11')
                self.assert_restored()

    def test_automatic_policy_requires_kernel_support_before_stopping_network(self):
        self.endpoint_parameter().unlink()
        self.state['uci']['hg1.main.mode']='router'
        result=self.run_policy()
        self.assertNotEqual(result.returncode,0)
        self.assertIn('requires the matching HG1 kernel',result.stderr)
        self.assertFalse(any(x.startswith('network:') for x in self.state['events']))
        self.assert_restored()
        self.state['uci']['hg1.main.omci_policy']='manual'
        result=self.run_policy()
        self.assertEqual(result.returncode,0,result.stderr)
    def test_invalid_render_does_not_stop_network(self):
        self.state['failures']=['hg1-vlan:render:1']
        r=self.run_policy();self.assertNotEqual(r.returncode,0)
        self.assertNotIn('network:stop',self.state['events'])
    def test_translation_failure_rolls_back_before_restarting(self):
        # Fail every new-policy application; restoration has a distinct path.
        original=ADAPTER.replace("failure=key+':'+str(s['calls'][key]) in s['failures']", "failure=(name=='hg1-vlan' and a[0]=='apply' and a[1].endswith('/vlan-policy'))")
        (self.root/'bin/hg1-vlan').write_text(original)
        r=self.run_policy();self.assertNotEqual(r.returncode,0)
        self.assert_restored()
        events=self.state['events']
        restore=next(i for i,e in enumerate(events) if e.startswith('hg1-vlan:apply ') and e.endswith('/vlan-previous'))
        self.assertLess(restore,events.index('network:start'))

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
                  'set network.wan.disabled=1','set network.wan6.disabled=1',
                  'set firewall.@defaults[0].flow_offloading_hw=0',
                  'add_list network.hg1_bridge.ports=gpon0'):
            self.assertIn(v,self.state['policy'])

    def test_router_removes_guard_and_can_enable_software(self):
        self.param.write_text('1\n');(self.root/'guard').write_text('table bridge hg1_guard { old; }\n')
        self.state['uci'].update({'hg1.main.mode':'router','hg1.main.acceleration':'software',
                                  'network.hg1_bridge.ports':'eth0 gpon0'})
        r=self.run_policy();self.assertEqual(r.returncode,0,r.stderr)
        self.assertEqual(self.param.read_text().strip(),'0')
        self.assertFalse((self.root/'guard').exists())
        for v in ('set network.wan.auto=1','set dhcp.lan.ignore=0',
                  'set network.wan.disabled=0','set network.wan6.disabled=0',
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

    def make_vlan(self, parent='12'):
        self.state['uci']['network.wan.device']='gpon0.20'
        net=self.root/'sys/class/net'
        (net/'gpon0').mkdir(parents=True)
        (net/'gpon0/ifindex').write_text('12\n')
        (net/'gpon0.20').mkdir()
        (net/'gpon0.20/iflink').write_text(parent+'\n')
        return net/'gpon0.20/iflink'

    def test_passthrough_retires_only_saved_wan_vlan_before_network_start(self):
        child=self.make_vlan()
        result=self.run_policy()
        self.assertEqual(result.returncode,0,result.stderr)
        self.assertFalse(child.exists())
        events=self.state['events']
        self.assertLess(events.index('uci:batch'), events.index('ip:link delete dev gpon0.20'))
        self.assertLess(events.index('ip:link delete dev gpon0.20'),events.index('network:start'))

    def stacked_wan(self):
        self.state['uci'].update({
            'network.wan.device': 'internet', 'network.inner': 'device', 'network.inner.name': 'internet',
            'network.inner.type': '8021q', 'network.inner.ifname': 'operator', 'network.inner.vid': '20',
            'network.outer': 'device', 'network.outer.name': 'operator', 'network.outer.type': '8021ad',
            'network.outer.ifname': 'gpon0', 'network.outer.vid': '400',
        })
        self.state['link_details'] = {'operator': 'vlan protocol 802.1ad id 400',
                                      'internet': 'vlan protocol 802.1Q id 20'}
        net = self.root/'sys/class/net'
        for dev, idx, parent in (('gpon0', 1, None), ('operator', 2, 1), ('internet', 3, 2)):
            (net/dev).mkdir(parents=True)
            (net/dev/'ifindex').write_text(str(idx)+'\n')
            if parent is not None:
                (net/dev/'iflink').write_text(str(parent)+'\n')
        (net/'operator/upper_internet').symlink_to(net/'internet')
        return net

    def test_stacked_wan_retirement_preserves_other_consumers_and_checks_exact_vid(self):
        net = self.stacked_wan()
        (net/'operator/upper_shared').mkdir()
        self.assertNotEqual(self.run_policy().returncode, 0)
        self.assertFalse(any(e.startswith('ip:link delete dev') for e in self.state['events']))
        (net/'operator/upper_shared').rmdir()
        self.state['link_details']['operator'] = 'vlan protocol 802.1ad id 4000'
        self.assertNotEqual(self.run_policy().returncode, 0)
        self.assertFalse(any(e.startswith('ip:link delete dev') for e in self.state['events']))
        self.state['link_details']['operator'] = 'vlan protocol 802.1ad id 400'
        self.assertEqual(self.run_policy().returncode, 0)
        self.assertEqual([e for e in self.state['events'] if e.startswith('ip:link delete dev')],
                         ['ip:link delete dev internet', 'ip:link delete dev operator'])

    def test_stacked_wan_uses_outer_vid_without_shadowing_user_device(self):
        self.stacked_wan()
        self.state['uci']['hg1.main.mode'] = 'router'
        result = self.run_policy('plan')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotIn('set network.hg1_pppoe_link=', result.stdout)
        self.assertIn('set network.hg1_pppoe_parent.name=gpon0', result.stdout)
        (self.root/'proc/hg1_optics').write_text('{"running":1}')
        parameter = self.endpoint_parameter().with_name('onu_wan_vlan')
        parameter.write_text('20\n')
        result = self.run_policy('sync-service-vlan')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(parameter.read_text(), '400\n')
        self.state['uci']['gpon.identity.service_vlan'] = '0'
        self.assertEqual(self.run_policy('sync-service-vlan').returncode, 0)
        self.assertEqual(parameter.read_text(), '0\n')

    def test_implicit_padded_wan_retires_netifds_decimal_device_name(self):
        child = self.make_vlan()
        self.state['uci']['network.wan.device'] = 'gpon0.0020'
        result = self.run_policy()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(child.exists())

    def test_vanished_vlan_does_not_need_a_delete(self):
        self.state['uci']['network.wan.device']='gpon0.20'
        self.assertEqual(self.run_policy().returncode,0)
        self.assertFalse(any(x.startswith('ip:') for x in self.state['events']))

    def test_vlan_with_another_parent_is_never_deleted(self):
        child=self.make_vlan('99')
        self.assertNotEqual(self.run_policy().returncode,0)
        self.assertTrue(child.exists())
        self.assertFalse(any(x.startswith('ip:link delete') for x in self.state['events']))
        self.assert_restored()

    def test_failed_vlan_retirement_rolls_back_policy(self):
        child=self.make_vlan()
        self.state['failures']=['ip:link delete dev gpon0.20:1']
        self.assertNotEqual(self.run_policy().returncode,0)
        self.assertTrue(child.exists())
        self.assert_restored()

    def test_router_keeps_custom_lan_dhcp_settings(self):
        self.state['uci'].update({'hg1.main.mode':'router', 'dhcp.lan.ignore':'1',
            'dhcp.lan.ra':'relay', 'dhcp.lan.dhcpv6':'relay', 'dhcp.lan.ndp':'relay'})
        result=self.run_policy('plan')
        self.assertEqual(result.returncode,0,result.stderr)
        for line in ('set dhcp.lan.ignore=1','set dhcp.lan.ra=relay',
                     'set dhcp.lan.dhcpv6=relay','set dhcp.lan.ndp=relay'):
            self.assertIn(line,result.stdout)

    def test_ipv6_toggle_restores_custom_lan_modes_after_passthrough(self):
        configured = {'ra': 'relay', 'dhcpv6': 'hybrid', 'ndp': 'relay'}
        self.state['uci'].update({'hg1.main.mode': 'router', 'hg1.main.ipv6': '0',
                                  **{'dhcp.lan.' + key: value for key, value in configured.items()}})
        for mode in ('router', 'router', 'passthrough', 'router'):
            self.state['uci']['hg1.main.mode'] = mode
            result = self.run_policy()
            self.assertEqual(result.returncode, 0, result.stderr)
            for key in configured:
                self.assertEqual(self.state['uci']['dhcp.lan.' + key], 'disabled')
        self.state['uci'].update({'network.wan.ipv6': 'auto', 'dhcp.lan.ignore': '1'})
        result = self.run_policy()
        self.assertEqual(result.returncode, 0, result.stderr)
        for key, value in configured.items():
            self.assertEqual(self.state['uci']['dhcp.lan.' + key], value)
        self.assertEqual(self.state['uci']['dhcp.lan.ignore'], '1')
        self.assertNotIn('hg1.ipv6_saved', self.state['uci'])

    def test_ipv6_enable_restores_server_defaults_for_preexisting_disabled_state(self):
        self.state['uci'].update({'hg1.main.mode': 'router', 'hg1.main.ipv6': 'auto',
                                  'hg1.main.applied_ipv6': '0', 'dhcp.lan.ra': 'disabled',
                                  'dhcp.lan.dhcpv6': 'disabled', 'dhcp.lan.ndp': 'disabled'})
        result = self.run_policy()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.state['uci']['dhcp.lan.ra'], 'server')
        self.assertEqual(self.state['uci']['dhcp.lan.dhcpv6'], 'server')
        self.assertEqual(self.state['uci']['dhcp.lan.ndp'], 'disabled')

    def test_passthrough_saves_then_router_restores_custom_dhcp_policy(self):
        self.state['uci'].update({'dhcp.lan.ignore':'1','dhcp.lan.ra':'disabled',
                                 'dhcp.lan.dhcpv6':'relay','dhcp.lan.ndp':'relay'})
        first=self.run_policy('plan')
        self.assertEqual(first.returncode,0,first.stderr)
        for key,value in [('ignore','1'),('ra','disabled'),('dhcpv6','relay'),('ndp','relay')]:
            self.assertIn('set hg1.router_saved.'+key+'='+value,first.stdout)
            self.state['uci']['hg1.router_saved.'+key]=value
        self.state['uci'].update({'hg1.router_saved':'router_dhcp','hg1.main.mode':'router',
                                  'dhcp.lan.ignore':'1','dhcp.lan.dhcpv6':'disabled'})
        second=self.run_policy('plan')
        self.assertEqual(second.returncode,0,second.stderr)
        self.assertIn('set dhcp.lan.dhcpv6=relay',second.stdout)
        self.assertIn('delete hg1.router_saved',second.stdout)

    def test_pppoe_separates_ethernet_and_ppp_mtu(self):
        self.state['uci']['hg1.main.mode']='router'
        self.state['uci']['network.wan.mtu']='1492'
        for device in ('gpon0','gpon0.20'):
            with self.subTest(device=device):
                self.state['uci']['network.wan.device']=device
                r=self.run_policy('plan');self.assertEqual(r.returncode,0,r.stderr)
                self.assertIn('set network.hg1_pppoe_link.name='+device+'\n',r.stdout)
                self.assertIn('set network.hg1_pppoe_link.mtu=1500\n',r.stdout)
                self.assertNotIn('set network.wan.mtu=',r.stdout)
                self.assertEqual('set network.hg1_pppoe_parent.mtu=1500\n' in r.stdout,
                                 device=='gpon0.20')

    def test_leaving_pppoe_removes_owned_lower_device_overrides(self):
        self.state['uci'].update({'network.hg1_pppoe_link':'device',
                                  'network.hg1_pppoe_parent':'device'})
        for mode,proto in (('passthrough','pppoe'),('router','dhcp')):
            self.state['uci'].update({'hg1.main.mode':mode,'network.wan.proto':proto})
            r=self.run_policy('plan');self.assertEqual(r.returncode,0,r.stderr)
            for section in ('hg1_pppoe_link','hg1_pppoe_parent'):
                self.assertIn('delete network.'+section+'\n',r.stdout)
                self.assertNotIn('set network.'+section+'=',r.stdout)

    def test_invalid_wan_device_cannot_inject_policy_or_stop_network(self):
        self.state['uci'].update({'hg1.main.mode':'router',
                                  'network.wan.device':'gpon0\ncommit firewall'})
        self.assertNotEqual(self.run_policy().returncode,0)
        self.assertFalse(any(x.startswith('network:') for x in self.state['events']))
        self.assert_restored()


class PPPoESoftwareFlowtable(unittest.TestCase):
    def test_add_only_the_live_ppp_device_on_an_existing_software_carrier(self):
        source = SOURCE.with_name('pppoe-software-flowtable.sh').read_text()
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            net = work / 'net'
            (net / 'pppoe1').mkdir(parents=True)
            (net / 'pppoe1/type').write_text('512\n')
            script = work / 'include.sh'
            script.write_text(source.replace('/sys/class/net/', str(net) + '/'))
            wrapper = """
nft() {
    if [ "$1" = list ]; then printf '%s\\n' "$TABLE"; else printf '%s\\n' "$*" >> "$CHANGES"; fi
}
ubus() { echo fixture; }
jsonfilter() {
    case "$4" in '@.up') echo "$UP";; '@.proto') echo "$PROTO";;
        '@.device') echo 'gpon0.100';; '@.l3_device') echo "$PPP";; esac
}
. "$1"
"""
            table = 'devices = { "br-lan", "gpon0.100" }'
            changes = work / 'changes'
            baseline = dict(TABLE=table, CHANGES=str(changes), UP='true', PROTO='pppoe', PPP='pppoe1')
            for overrides, expected in (
                    ({}, True), ({'TABLE': table + '\nflags offload;'}, False),
                    ({'TABLE': table + ' "pppoe1"'}, False),
                    ({'TABLE': 'devices = { "br-lan", "gpon0.1000" }'}, False),
                    ({'UP': 'false'}, False), ({'PROTO': 'dhcp'}, False),
                    ({'PPP': 'other'}, False), ({'PPP': '../pppoe1'}, False)):
                with self.subTest(overrides=overrides):
                    changes.write_text('')
                    proc = subprocess.run(['sh', '-c', wrapper, 'test', str(script)],
                                          env={**os.environ, **baseline, **overrides},
                                          text=True, capture_output=True)
                    self.assertEqual(proc.returncode, 0, proc.stderr)
                    lines = changes.read_text().splitlines()
                    self.assertEqual(len(lines), int(expected))
                    if expected:
                        self.assertIn('devices = { "pppoe1" }', lines[0])

if __name__=='__main__':unittest.main(verbosity=2)
