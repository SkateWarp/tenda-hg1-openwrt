#!/usr/bin/env python3
"""Check tag-stack and direction semantics in the shipped overview renderer."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import unittest
ROOT = Path(__file__).resolve().parents[2]
NODE = shutil.which('node') or os.environ.get('HG1_TEST_NODE')
SOURCE = ROOT/'package/utils/luci-app-hg1/htdocs/overview.js'

@unittest.skipUnless(NODE, 'Node is required for the diagram semantics checks')
class DiagramSemantics(unittest.TestCase):
    def model(self, rule):
        script = '''const fs = require('fs');
const source = fs.readFileSync(process.argv[1], 'utf8');
const factory = new Function('rpc', '_', source.slice(0, source.lastIndexOf('return view.extend(')) + 'return ruleModel;');
const model = factory({declare: () => () => {}}, text => text);
console.log(JSON.stringify(model(JSON.parse(process.argv[2]))));'''
        result = subprocess.run([NODE, '-e', script, str(SOURCE), json.dumps(rule)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        return json.loads(result.stdout)

    def test_outer_removal_preserves_any_inner_service_vlan(self):
        result = self.model(dict(depth='2', outer_vid='500', outer_proto='802.1ad', inner_proto='802.1Q', operation='pop_outer'))
        self.assertEqual(result['input'][0], {'vid':'500','protocol':'802.1ad'})
        self.assertEqual(result['output'], [{'protocol':'802.1Q'}])

    def test_inner_retag_and_outer_removal_have_distinct_outputs(self):
        rule = dict(depth='2', outer_vid='500', outer_proto='802.1ad', inner_vid='100', inner_proto='802.1Q', new_vid='200')
        keep = self.model(dict(rule, operation='retag_inner'))
        remove = self.model(dict(rule, operation='pop_retag_inner'))
        self.assertEqual(keep['output'], [{'vid':'500','protocol':'802.1ad'}, {'vid':'200','protocol':'802.1Q'}])
        self.assertEqual(remove['output'], [{'vid':'200','protocol':'802.1Q'}])
        self.assertEqual(keep['input'][1]['vid'], '100')

    def test_push_and_single_tag_removal_do_not_invent_inner_tags(self):
        push = self.model(dict(depth='0', operation='push_outer', new_vid='20', new_proto='802.1Q'))
        pop = self.model(dict(depth='1', outer_vid='20', operation='pop_outer'))
        self.assertEqual(push['input'], [])
        self.assertEqual(push['output'], [{'vid':'20','protocol':'802.1Q'}])
        self.assertEqual(pop['output'], [])

    def test_acceleration_policy_explains_applied_settings_and_older_receipts(self):
        script = '''const fs = require('fs');
String.prototype.format = function(value) { return this.replace('%s', value); };
const source = fs.readFileSync(process.argv[1], 'utf8');
const build = new Function('rpc', '_', source.slice(0, source.lastIndexOf('return view.extend(')) + 'return accelerationText;');
const render = build({declare: () => () => {}}, value => value);
const rows = JSON.parse(process.argv[2]).map(([policy, saved]) => render(policy, saved));
console.log(JSON.stringify(rows));'''
        hw = dict(acceleration_requested='hardware', software_offload=1, hardware_offload=0)
        reasons = {
            'mode': 'router mode', 'translation': 'CPU forwarding', 'bridge': 'bridge directly',
            'endpoint': 'Both OMCI interfaces', 'omci': 'Automatic OMCI', 'wan': 'WAN protocol',
            'gem': 'incoming GPON service', 'driver': 'Ethernet driver',
        }
        cases = [(dict(hw, hardware_fallback=key), 'hardware') for key in reasons]
        cases.extend([
            (dict(hw, hardware_offload=1), 'hardware'),
            ({'software_offload': 1, 'hardware_offload': 0}, 'hardware'),
            ({'software_offload': 0, 'hardware_offload': 0, 'translation_rules': 1}, 'off'),
            ({}, 'hardware'),
            (dict(hw, hardware_fallback='omci'), 'off'),
        ])
        run = subprocess.run([NODE, '-e', script, str(SOURCE), json.dumps(cases)],
                             capture_output=True, text=True, check=True)
        rendered = json.loads(run.stdout)
        for i, detail in enumerate(reasons.values()):
            self.assertIn('The applied policy requested hardware flow offload', rendered[i])
            self.assertIn(detail, rendered[i])
        hardware, legacy, translated, pending, changed = rendered[len(reasons):]
        self.assertIn('firewall allows hardware flow offload', hardware)
        self.assertIn('ASIC traffic has not been verified', hardware)
        self.assertIn('The saved configuration requests hardware flow offload', legacy)
        self.assertIn('enables software flow offload', legacy)
        self.assertNotIn('The applied policy requested', legacy)
        self.assertIn('CPU forwarding', translated)
        self.assertEqual(pending, 'The saved configuration requests hardware flow offload.')
        self.assertIn('The applied policy requested hardware flow offload', changed)
        self.assertIn('The saved configuration requests no flow offload', changed)

    def test_service_graph_never_treats_provisioning_as_installed_traffic(self):
        script = '''const fs = require('fs');
String.prototype.format = function(...args) { let i=0;return this.replace(/%s/g,()=>String(args[i++])); };
const source = fs.readFileSync(process.argv[1], 'utf8');
const factory = new Function('rpc', '_', source.slice(0, source.lastIndexOf('return view.extend(')) + 'return serviceModel;');
const model = factory({declare: () => () => {}}, text => text);
const base = {flags:7,blocked:0,alloc:0,mapper:0,pbit_mask:0x45,uni_class:329,direction:3,programs:[0,null,null,null,null]};
console.log(JSON.stringify([model(base,false),model({...base,flags:15,installed:3},true),model({...base,blocked:1,installed:3,legacy:[0,null,null,null,null]},true),model({...base,uni_class:11,direction:2},false),model({...base,installed:1},true),model({...base,installed:2},true),model({...base,installed:3},true),model({...base,installed:3},false),model({...base,programs:[],legacy:[0,null,null,null,null]},true),model({...base,legacy:[null,null,null,null,1]},true),model({...base,programs:[],legacy:[]},true),model({...base,blocked:1},false)]));'''
        run = subprocess.run([NODE, '-e', script, str(SOURCE)], capture_output=True, text=True, check=True)
        views = json.loads(run.stdout)
        self.assertTrue(all(view['pending'] for view in views[:4]))
        self.assertEqual([v['state'] for v in views[4:7]], ['Upstream active; downstream pending',
            'Downstream active; upstream pending','Policy active'])
        self.assertTrue(all(not v['pending'] for v in views[4:7]))
        self.assertTrue(views[7]['pending'])
        self.assertEqual(views[0]['state'], 'Provisioned; policy not installed')
        self.assertEqual(views[0]['allocation'], 'Allocation 0')
        self.assertEqual(views[0]['priority'], '0, 2, 6')
        self.assertEqual(views[1]['state'], 'Locked by the OLT')
        self.assertEqual(views[2]['state'], 'Conflicting VLAN operations')
        self.assertEqual(views[3]['interfaceName'], 'Ethernet UNI')
        self.assertEqual(views[3]['direction'], '→')
        self.assertEqual(views[8]['action'], 'VLAN policies: 1')
        self.assertEqual(views[9]['action'], 'VLAN policies: 2')
        self.assertEqual(views[10]['action'], 'No VLAN operation')
        self.assertEqual(views[11]['state'], 'Operation not supported')

if __name__ == '__main__':
    unittest.main()
