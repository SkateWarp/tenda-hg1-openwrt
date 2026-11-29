# Resolving a downstream GEM before qualifying hardware NAT

The RTL9602C has a 12-bit GEM Port-ID on the fibre and a separate index for the slot that receives it. Knowing an Internet VLAN or its upstream queue does not identify that downstream slot. Two different GEM Port-IDs can even have the same low seven bits.

The optical module now adds `downstream_cam` to the existing read-only `/proc/gpon_services` JSON. It copies every valid downstream Ethernet association and one publication epoch while holding the receive binding lock. It samples receive admission once and formats the JSON after unlocking. Looking up the whole table preserves ambiguous intermediate assignments when a service moves. The snapshot consults the driver's cached CAM and traffic-type readbacks. Reading it sends no hardware commands. The service graph and CAM have separate snapshots. A CAM association can exist while the graph has unresolved routes. An empty map cannot establish subscriber ownership.

To identify two CAM indices, obtain their GEM assignments independently from the local service configuration or a controlled OLT. Save one reading of `/proc/gpon_services` and run the following on the test host. The numbers here are synthetic.

```sh
python3 tools/downstream_gem_keys.py services.json --routed-gem 261 --comparison-gem 389
```

The test returns routed index 77 and comparison index 5. The tool requires each selected GEM to have exactly one slot. A missing or repeated assignment, a closed receive gate, an exhausted epoch or malformed input gives a nonzero exit status. Re-read after any service change. Epochs are local to one loaded optical module and can restart at the same number. A snapshot identifies candidate match keys. It does not classify a service as routed or bridged, track a packet inside the chip or establish the order of ACL and NAPT.

## Silicon and driver references

In the Realtek RTL9602C SDK, `dal_rtl9602c_acl.c` maps the GEM-port template to `GEMIDXLLIDX`. The downstream branch in `dal_rtl9602c_classify.c` limits the `tos_gemidx` mask to seven bits. The downstream GPON getter accepts a table index and returns the GEM configuration stored there. The packet, byte, Ethernet RX and Ethernet forwarded counter getters select their index with a register write. The L34 HSB and HSA layouts expose forwarding metadata without a downstream GEM index. These interfaces explain how to choose candidate keys. None of the inspected interfaces reports whether a GEM check preceded a particular reverse NAPT hit. Source hashes identify the inspected SDK files in the receipt.

The ODI switch driver also keeps a downstream slot-to-GEM table under the lock covering the CAM and traffic flags. Its ACL measurement code documents why a counting rule can match a frame that still forwards. The dedicated routed-WAN adapter in the inspected local ODI fork does not associate a downstream GEM with its NAPT hit. The local fork hashes are recorded separately from the public reference. [ODI downstream GEM implementation](https://github.com/AndreZiviani/odi-oss/blob/1e73e619d256af442a572765eb48fd28bc72492b/kernel/extra/drivers/net/ethernet/odi/odi_switch_ds_gem.c)

## Executed checks

On native Linux and in big-endian MIPS QEMU, the production HG1 RX loop received identical tagged PPPoE IPv4/UDP frames through CAM slots 77 and 5. The applied service policy translated VLAN 500 to 100 on GEM 261 and preserved the complete frame on GEM 389. The fixture compared every delivered byte for a PPTP Ethernet UNI and a VEIP under both NAPI and polling. Both frames reached the driver's WAN receive device. Packet delivery beyond that device, including Linux routing, bridging and NAPT, is outside this fixture.

The same suite covered duplicate owners, withdrawal, reassignment, invalid Port-IDs, receive-only admission, loss of admission and epoch exhaustion. The native service test parsed the real proc formatter with two available owners, a duplicate, and a closed gate. The host resolver rejected ambiguous inputs and selected the two exact keys from that formatter. Full pinned source preparation succeeded. A control replay reproduced the existing Linux 6.18.63 optical module byte for byte. Two independent target builds of the changed compilation unit and module produced identical candidate files. There was no installation or field run. [Qualification receipt](qualification.json)

An isolated silicon comparison still needs two independently identifiable, already provisioned downstream GEMs carrying identical inner Ethernet, VLAN, PPPoE and IP/port headers. Capture the egress separately for each input and verify the expected translated return, preserved comparison service and repeated translated return against the same established hardware flow. Sampling the same input twice does not test isolation. Stop the comparison on service reassignment, module reload or loss of admission. An ACL hit, aggregate optical counter or host-side NAT result alone cannot establish that this chip excluded the other service before its reverse rewrite. The existing hardware-offload guard remains closed.
