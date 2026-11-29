#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
import copy
import unittest
from freshness import assess

def capture(n,m):
    return f'stable=1 valid=1 source=0 command=0 mode=0 input_port=0 input_len={n} result_port=0 result_len={m}'
def valid():
    return dict(isolated_link=True,copper_port=0,baseline=capture(66,66),shots=[
        dict(ethernet_bytes_without_fcs=n, observed_ingress_frames=1, sample=capture(n+4,n+4))
        for n in (107,281,563)])

class Freshness(unittest.TestCase):
    def test_changing_result(self):
        self.assertEqual(assess(valid())['output_adjustment'],4)
    def test_stale_or_invalid(self):
        for key, old, new in [('sample','result_len=285','result_len=111'),
                              ('sample','result_port=0','result_port=2'),
                              ('sample','valid=1','valid=0'),
                              ('sample','stable=1','stable=0'),
                              ('sample','source=0','source=1'),
                              ('sample','command=0','command=1'),
                              ('sample','mode=0','mode=2')]:
            r=valid()
            r['shots'][1][key]=r['shots'][1][key].replace(old,new)
            with self.subTest(field=old), self.assertRaises(ValueError):
                assess(r)
    def test_ambiguous_and_replay(self):
        for mutate in (lambda r: r.update(isolated_link=False),
                       lambda r: r.update(baseline=r['shots'][0]['sample']),
                       lambda r: r['shots'][0].update(observed_ingress_frames=2),
                       lambda r: r['shots'][1].update(**copy.deepcopy(r['shots'][0]))):
            r=valid(); mutate(r)
            with self.assertRaises(ValueError): assess(r)

if __name__ == '__main__':
    unittest.main()
