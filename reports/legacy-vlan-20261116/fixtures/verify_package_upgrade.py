from pathlib import Path
import sys
from types import SimpleNamespace
b=Path('/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware')
sys.path.insert(0,str(b/'tools/tenda-hg1'))
import qemu_packages
# Only the application changes in this image. Keep the installed r8 backend
# and exercise the actual released application 10 to 11 transition.
qemu_packages.PACKAGES=[('luci-app-hg1','10','11')]
qemu_packages.test(SimpleNamespace(kernel=Path('/home/anyelo/hg1-qc-vlan-build2/linux/vmlinux'),
 output=Path('/home/anyelo/hg1-legacy-vlan-20261116/qemu-packages'),
 previous=Path('/home/anyelo/hg1-manual-receive-20261116/signed-apks'),
 node=Path('/home/anyelo/.nvm/versions/node/v22.16.0/bin/node'),
 playwright=Path('/home/anyelo/.cache/ms-playwright-go/1.50.1/package'),
 browser=Path('/home/anyelo/.local/opt/chrome-linux64/chrome')))
