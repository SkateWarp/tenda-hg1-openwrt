#!/usr/bin/env python3
"""Exercise read-only inventory and table freezes using the production ME model."""
import os
import unittest
from unittest.mock import patch
import test_omci_services as service_tests


class MibDumpTests(unittest.TestCase):
    def test_core_with_huawei(self):
        with patch.dict(os.environ, {'HG1_MIB_DUMP_NO_HUAWEI': ''}):
            service_tests.OmciServiceTests.run_service(self, 'omci_mib_dump_test.c')

    def test_core_without_huawei(self):
        with patch.dict(os.environ, {'HG1_MIB_DUMP_NO_HUAWEI': '1'}):
            service_tests.OmciServiceTests.run_service(self, 'omci_mib_dump_test.c')


if __name__ == '__main__':
    unittest.main()
