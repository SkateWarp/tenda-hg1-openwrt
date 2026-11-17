# GPON kernel module boundary

The Linux 6.18.63 cross-build linked the RTL9602C Ethernet driver into the kernel and linked the GPON MAC, optical sequencer and protocol implementation into luna_gpon.ko. The symbol audit confirms that the module owns the PBO initializer, PLOAM engine, RTL8290B cold initializer and OMCI model. The module has the expected MIPS32 big-endian ABI and no exit routine.

Twelve component tests passed. The attachment fixture compiles the production attachment and reset code with a modeled device. It covers Ethernet reset before the optional owner is loaded, an allocation or optical init failure, a racing reset, a racing shutdown and reset retry. The existing tests cover continued NIC, GPON shutdown, TX, RX and offload behavior.

GLM 5.3 reviewed reset and attach ordering at maximum effort through OpenCode Go. The implementation uses the Ethernet mutex around the entire transaction and retains the existing inner optical lock. The Ethernet probe publishes its diagnostic pointer after successful netdev registration. The offload fixture was updated to model the terminal state and the two supported multicast build conditions.

The package recipe can build the matching GPON APK. Image assembly, installation with the package manager and Ethernet-only boot require qualification on the complete firmware profile. Hardware tests still need to verify TX_DISABLE, Ethernet access and the optical attach sequence.
