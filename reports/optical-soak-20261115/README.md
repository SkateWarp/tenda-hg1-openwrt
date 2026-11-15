# Sustained GPON supervision at O1

The physical HG1 used the panel qualification build in RAM with the fibre disconnected. Normal startup completed both RTL8290B calibration phases. Over 661.47 seconds the device stayed at O1 with loss of signal asserted. The final sample recorded 4,966 event cycles and 199 DDMI cycles, with zero optical errors. Available memory ranged from 6,548 to 6,848 KiB across the thirteen samples. The driver identified the active RTL8290B throughout the run. [Panel qualification](../panel-migration-20261115/README.md) · [Timed samples](result.json)

The provisioner temporarily enabled optical startup without committing the setting. Disabling it stopped supervision and closed transmission. In this build, a second enable after the clean stop produced the reboot-required marker and kept the driver inhibited. After the comparison, the original configuration and access files, all NOR contents and authenticated LuCI were verified.
