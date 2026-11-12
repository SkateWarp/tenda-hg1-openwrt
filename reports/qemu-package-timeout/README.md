# Package laboratory timeout and follow-up

The first complete package run timed out while checking the installed LuCI package version after reboot. Its three browser uploads and configuration comparisons had succeeded. This run was concurrent with other QEMU laboratories, but concurrency has not been established as the cause. The original failing report and console logs are retained under `initial-attempt`.

A diagnostic boot used a copy of the failed persistent overlay and successfully ran the same APK query and version comparison. A separate complete execution then repeated the laboratory alone, using the identical firmware and unchanged test timeouts. All three signed LuCI uploads, rejection of the unsigned package, installed versions and saved settings across reboot passed. The successful complete run is recorded in `../qemu-packages`.

The initial timeout remains unexplained. These follow-ups do not prove that it cannot recur or that it was purely a host-side problem. Only reports and console evidence are distributed; the private guest overlay and generated guest keys are excluded.
