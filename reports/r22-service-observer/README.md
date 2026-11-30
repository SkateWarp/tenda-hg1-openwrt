# Downstream service observers for the sealed r22 driver

The r22 build exports a read-only API for confirmed receive bindings. A small GPL module can therefore observe a positive slot-to-GEM association while the installed optical driver continues to run. The complete CAM table under its publication lock and the active packet-policy generation and flow array remain private to the optical module. Those fields need the separate diagnostic build below. Neither artifact belongs to the normal firmware or package feed. [Confirmed receive API](../../overlay/target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek/luna_rx_binding.inc)

| Artifact | Size | SHA-256 |
| --- | ---: | --- |
| Sealed control `luna_gpon.ko` | 402,348 bytes | `dd9de9de0276c344b3cd2003d5460817fde76f3009a8fa4cb72cb3facce5889a` |
| Optional `hg1_r22_cam_observe.ko` | 3,696 bytes | `7fb9f12f876257743922100a602cd2c350940130753a1e68d2b6b41b76ab401e` |
| Temporary `luna_gpon-r22-ownership-diag1.ko` | 404,564 bytes | `1ff73bd55604975eb85c0a3de9ea47d9e4b010662082afc2633525cec22316f1` |

## Reading the sealed driver

The companion is linked directly to the four optical exports for receive readiness, epoch observation, binding snapshot and binding validation. Its only interface is the root-readable `/proc/hg1_r22_cam`. On a qualified RAM trial with the sealed r22 provider already loaded, the companion can be loaded from tmpfs and read alongside the separate passive switch observer. It has no register mapping, background work or writable setting. A conflicting proc entry, unavailable randomness or a different device prevents registration. On this kernel modules stay loaded until the next reboot. Each read obtains a fresh snapshot. A gate observed closed at an endpoint, an exhausted epoch or a binding generation change during the scan returns `EAGAIN` without any partial result.

Each positive entry includes its slot, 12-bit GEM identifier and publication version. The reader requests 1,288 bytes of transient kernel heap per active read, exclusive of the standard seq-file buffer. It checks 128 slots with separate short driver lock acquisitions, validates each positive binding and rereads the global epoch. The compiled MIPS proc reader itself uses an 88-byte stack frame. An admission gate can briefly close between slot checks without changing the CAM epoch. A missing entry therefore cannot prove that the table lacked a second assignment. The regression models a gate change that makes a valid slot disappear from the output. [Companion source and tests](../../tools/r22_service_observer/)

For the host checker, complete a read of `/proc/hg1_r22_cam`, then a read of `/proc/hg1_ale_observe`, then a second read of the companion. Save the three records in that order. The command below uses local copies and requires independently established PON ingress in the switch parser numbering.

```sh
python3 tools/join_r22_cam.py before.json switch.txt after.json --pon-port "$verified_pon_port"
```

A positive result identifies a driver binding for the sampled numeric index at both endpoints. The companion works in manual mode when the driver's receive gate is open. A change in observer instance, global epoch or selected slot version rejects the window. A repeated GEM among the observed positives also rejects it. This output does not establish CAM uniqueness during an unobserved gate transition, a matching installed policy, or the identity and age of the latched frame. [Positive binding checker](../../tools/join_r22_cam.py)

## Reading the full policy

The second artifact is an opt-in r22 diagnostic provider. It retains the internal Linux module name `luna_gpon` so its existing NIC consumers can use the same ABI. It cannot coexist with the sealed provider. It belongs in a separately planned RAM boot that starts with the diagnostic provider. The sealed kernel cannot unload and hot-swap the provider on a running service. The diagnostic artifact changes three read-only source fragments and has no release APK or autoload entry.

A read of `/proc/gpon_services` copies all confirmed Ethernet bindings under the CAM publication lock and copies the installed directions, flow and generation under the packet-policy lock. The host checker compares two service reads bracketing one switch read. Only one matching installed downstream flow and route is sufficient. In manual mode or with no published policy, use the positive binding observer for the more limited result. On MIPS the service formatter uses a 296-byte stack frame and calls a 336-byte CAM formatter. Both use the existing bounded 128 slots and 64 policy routes. A process formats text after unlocking. The diagnostics do not change the optical, packet forwarding or hardware NAT control paths. [Patch](../../tools/r22_service_observer/r22-ownership-diag1.patch) · [Policy checker and evidence limits](https://github.com/SkateWarp/tenda-hg1-openwrt/blob/ff83f1a11bc27ea6c91e6e7712fdc4496713a886/reports/ale-service-join/README.md)

## Reproduction and checks

The baseline is signed optical source `e76d2f4931e2756f816df141d8cf1e1d79c37fd7`. Use its paired OpenWrt/Linux 6.18.63 MIPS build configuration, toolchain, symbol table, native Kbuild flags and OpenWrt strip-kmod step. The corresponding native kernel package dependency is `6.18.63~d4749ed303dfa4cc408c268969ab1f88-r1`. A fresh control linked and stripped to the sealed SHA-256 above before comparison. In two separate build directories the companion reproduced byte for byte, as did the debug provider. The companion links to the installed `luna_gpon` under the paired kernel.

For the companion, build this directory with `M=$PWD/tools/r22_service_observer` against the configured kernel and its existing `Module.symvers`. To reproduce the debug provider, use a disposable copy of that same configured r22 kernel tree and apply the diagnostic patch at its root with `patch -p1 --fuzz=0`. Rebuild the normal `drivers/net/ethernet/realtek/luna_gpon.ko` target and strip exactly as for the control, saving the result under the diagnostic filename. A matching sealed control digest distinguishes the correct build inputs from another kernel with the same release string. [Kbuild recipe](../../tools/r22_service_observer/Makefile)

For a disposable prepared OpenWrt test tree, apply the [test-only patch](../../tools/r22_service_observer/r22-ownership-tests.patch) and run the packet-adapter and service-graph cases in its existing OMCI test runner against the diagnostic fragments. The separate companion test is `test_cam_observer.py --mips-cc "$CC"` in the tool directory.

The tests exercised the sealed binding owner directly on native and big-endian MIPS, including slot reuse, duplicate positives, revocation, transient gate closure and an exhausted epoch. The diagnostic provider's packet adapter and OMCI graph also passed on both architectures. The optical runtime/recovery suite passed on native and MIPS and the native simulated optical backend passed its fault cases. We compared the actual stripped module dependencies and build outputs. There has been no physical load of either new artifact. A positive CAM or policy result still requires independent evidence of parser-to-CAM port/index numbering, capture freshness and forwarding before it can identify a downstream ASIC hit. [Qualification receipt](qualification.json)
