#!/usr/bin/env python3
import unittest

from classify_optical_timeouts import candidate_boots, classify


def messages(*lines):
    return ['[    1.250000] luna-gpon: ' + line for line in lines]


class OpticalTimeouts(unittest.TestCase):
    def test_timeout_signatures_are_not_added_twice(self):
        c = classify(messages(
            'HG1 optical timeout during initial power request: initial power deadline',
            'HG1 optical timeout during runtime supervision: operation returned ETIMEDOUT',
            'HG1 optical timeout during runtime supervision: I2C read at register 0x55',
            'HG1 optical cold restart initial=-145 result=-145',
            'HG1 optical recovery cold restart initial=-145 result=0',
            'upstream inhibited, activation pending: -145',
            'BOSA setup: ETIMEDOUT',
        ))
        self.assertEqual((7,3,2,2,1,1), tuple(c[k] for k in (
            'timeout_lines','staged_timeouts','retry_reports_with_timeout','other_optical_timeouts',
            'retry_failed','retry_succeeded')))
        self.assertIsNone(c['distinct_optical_timeout_incidents'])

    def test_advisory_retry_and_abi(self):
        c = classify(messages('PON_IPSTS_US.PONIC_INITRDY not set after 200000us; proceeding',
                              'PON_IPSTS_US.PONIC_INITRDY ready after 0us',
                              'PON_IPSTS_US.PONIC_INITRDY not set after 200000us; proceeding',
                              'HG1 optical cold restart initial=-110 result=-140',
                              'BOSA reading -1450',
                              'qid 1 drain-out failed (-145)') +
                     ['echo "luna-gpon: optical error -145"', 'eth-test: ETIMEDOUT'])
        self.assertEqual((2,1,1,1,1,0,0), tuple(c[k] for k in (
            'readiness_waits','readiness_confirmations','waits_followed_by_readiness',
            'trailing_waits','other_driver_timeout_lines','timeout_lines','distinct_optical_timeout_incidents')))

    def test_split_discards_old_image_and_fails_closed(self):
        upgrade = 'upgrade-log upgrade: Upgrade completed\n'
        boot = ('U-Boot 2011.12.NA-svn198\n   Data Size: 1234 Bytes = 1 KB\nStarting kernel ...\n'
                '[ 7.0] mount_root: switching to jffs2 overlay\n')
        fault, = messages('HG1 optical cold restart initial=-145 result=0')
        text = fault+'\n'+upgrade+boot+fault+'\n'+boot
        self.assertEqual([1,0], [c['timeout_lines'] for c in candidate_boots(text,1234)])
        with self.assertRaises(ValueError):
            candidate_boots(text,222)
        with self.assertRaises(ValueError):
            candidate_boots(text+boot.split('Starting')[0],1234)
        with self.assertRaises(ValueError):
            candidate_boots(boot,1234)


if __name__ == '__main__':
    unittest.main()
