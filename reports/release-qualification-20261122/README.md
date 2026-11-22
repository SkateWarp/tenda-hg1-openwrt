# HG1 release qualification on 22 November 2026

The signed v3 single-slot candidate was built from source revision `3d50139` on the pinned OpenWrt snapshot `r0-17e9e83` with Linux 6.18.63. The bundle passed all 29 listed SHA-256 checks. GnuPG verified the checksum manifest and both firmware image signatures.

The physical HG1 accepted the exact 5,058,815-byte sysupgrade image in `sysupgrade -T`. The SHA-256 of the copy in the router's RAM matched the signed local image. The boot ID remained the same through validation. The currently installed firmware reported LuCI GPON package 34 and port policy 18, while the candidate supplies versions 35 and 19. [Physical image validation](physical-image-preflight.json)

Both MIPS Malta configurations booted the exact candidate SquashFS with 32 MiB of emulated RAM. LuCI responded over emulated Ethernet. The base ran with the optical driver and provisioning package absent. The guest installed the signed OMCI CLI package, kept it across a reboot and restored its packaged defaults through the normal factory-reset entry point. LuCI responded again after the reset. The Malta control kernels exercise userspace and package behavior. The HG1 optical transceiver, hardware NAT and onboard NOR remain physical test subjects. [First Malta run](malta-qemu-r2.json) · [Second Malta run](malta-qemu-r3.json)

The first QEMU attempt encountered a serial socket that existed before QEMU was ready to accept the connection. The runner now retries the connect operation within its existing startup deadline. Both completed runs used the corrected runner.

With fibre disconnected, the installed optical driver reported O1 with LOS, successful driver and activation initialization, and no pending NIC reset. The optical test on an active operator service still needs to verify O5 registration, OMCI provisioning, routed PPPoE and the services carried by the configured GEMs. Hardware NAT on the GPON route remains gated while downstream service isolation before NAT is unverified. [Routing policy qualification](../routed-acceleration-20261117/) · [Copper PPPoE throughput](../pppoe-throughput-20261118/)
