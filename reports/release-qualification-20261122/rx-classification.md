# Classifying queued downstream frames

The HG1 receive loop applies the OMCI policy in effect when it processes an Ethernet frame. We queued a 64-byte frame tagged with VLAN 500 on GEM 700 and kept its internal stream ID at 42. With the original rule the simulated IP stack received VLAN 100. With the policy withdrawn the frame was dropped. When the rule changed before the receive loop ran, the stack received VLAN 101. The fixture checked all 64 output bytes. Only the two VLAN ID bytes changed from the input frame.

The result held for the Ethernet PPTP and VEIP managed entities. We also moved the route from one logical endpoint to the other, changed its tag rule and kept the GEM. The already queued frame passed the new rule. The old policy decision failed generation validation after withdrawal in each case. Both endpoints use the same simulated `gpon0` receive sink. A retag within one endpoint is consistent with classification at receive time. Delivery to a different physical port or subscriber would require independent observation at those endpoints.

A separate comparison exercised release of GEM 700 and assignment of the same stream ID to GEM 701. The fixture supplied identical private test bytes in both cases. When the DMA ownership bit had cleared before the retirement scan, the real callback marked the descriptor and the receive loop dropped it. When the fixture kept the ownership bit set through the scan and cleared it after publication of GEM 701, the new rule delivered the old test frame with VLAN 101. The software sees a seven-bit stream ID in the descriptor. The timing of its completion relative to retirement is an explicit input to this test. Whether the HG1 ASIC can produce the late completion on a live optical line remains open. The existing pipeline diagnostic samples global occupancy. [Downstream retirement evidence](../downstream-retirement-20261116/README.md)

The fixture ran 16 policy transitions and four DMA orderings with native address and undefined-behavior sanitizers, then repeated them under big-endian MIPS QEMU. Each group covered NAPI and the polling caller. Its starting point was the prepared OpenWrt source tree for `3d50139`. The test compiles the candidate receive loop, binding, classifier, VLAN writer and policy implementation using the existing component runner. Packet arrival, register-independent ownership changes, hardware owner publication and the network stack are modeled. Both runs took place off-device.

Run the following command from the firmware repository with the prepared HG1 tree, including its build directory and MIPS toolchain. The runner builds in a temporary directory. [Test runner](../../tools/test_completed_rx_policy.py) · [Frame sequences and assertions](../../tools/completed_rx_policy.c)

```sh
python3 tools/test_completed_rx_policy.py /path/to/prepared/openwrt
```
