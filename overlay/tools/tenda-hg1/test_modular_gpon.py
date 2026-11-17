"""Exercise the production NIC attachment and reset gates with modeled hardware."""

from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
DRIVER = ROOT / 'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek'


class ModularGponTest(unittest.TestCase):
    def test_attachment_excludes_reset_and_shutdown(self):
        source = (DRIVER / 'rtl9602c_eth.c').read_text()
        attach = re.search(r'^int rtl9602c_pon_attach\(.*?^\}', source, re.M | re.S).group()
        with tempfile.TemporaryDirectory(prefix='hg1-pon-') as directory:
            work = Path(directory)
            (work / 'pon_attach.inc').write_text(attach + '\n')
            subprocess.run(['cc', '-std=gnu11', '-Wall', '-Wextra', '-Werror',
                            '-O1', '-pthread', '-I' + directory, '-I' + str(DRIVER),
                            str(Path(__file__).with_name('modular_gpon_test.c')),
                            '-o', str(work / 'modular-gpon')], check=True)
            subprocess.run([str(work / 'modular-gpon')], check=True, timeout=20)


if __name__ == '__main__':
    unittest.main()
