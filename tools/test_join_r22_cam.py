#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
import copy
import unittest
from join_r22_cam import assess


class R22Cam(unittest.TestCase):
    def setUp(self):
        self.line = ('stable=1 valid=1 source=0 command=0 mode=0 input_port=2 input_len=800 '
                     'result_port=2 result_len=800 input_pon_index=5 result_port_mask=192 '
                     'result_reason=0 result_l34_translation=0')
        self.before = dict(schema=1, observer_instance='00000000000adccd', cam_epoch='00000000000000fa',
                           positive_bindings=[dict(flow=5, gem=500, version='00000000000000ed')])
        self.after = copy.deepcopy(self.before)

    def reject(self):
        with self.assertRaises(ValueError):
            assess(self.before, self.line, self.after, 2)

    def test_positive(self):
        self.assertEqual(assess(self.before, self.line, self.after, 2)['gem'], 500)

    def test_omit(self):
        self.after['positive_bindings'] = []
        self.reject()

    def test_duplicate(self):
        self.after['positive_bindings'].append(dict(self.after['positive_bindings'][0],flow=8))
        self.reject()

    def test_unrelated_absence_is_inconclusive_for_that_other_slot(self):
        self.before['positive_bindings'].append(dict(flow=8, gem=389, version='00000000000000e0'))
        self.assertEqual(assess(self.before, self.line, self.after, 2)['result'], 'positive-cam-binding')

    def test_epoch_reset_and_positive_rebinding(self):
        for prop, val in [('cam_epoch','00000000000000ee'),('observer_instance','0000000000000040')]:
            self.after = dict(self.before, **{prop: val})
            self.reject()
        self.after = copy.deepcopy(self.before)
        self.after['positive_bindings'][0]['version'] = '00000000000000fa'
        self.reject()

    def test_wrong_port(self):
        with self.assertRaises(ValueError):
            assess(self.before, self.line, self.after, 1)


if __name__ == '__main__':
    unittest.main()
