# VLAN translation and QinQ on HG1

Use Remove outer tag to expose the inner VLAN of a QinQ service, or Remove both tags to terminate that stack on an untagged interface. Add two tags builds the return QinQ stack from an untagged frame with explicit inner and outer VID, TPID and priority. Add each direction as a separate rule.

LuCI's GPON → VLAN translation page configures up to 32 ordered rules. Each rule selects the GPON-to-local or local-to-GPON direction, the received tag count, outer TPID and VID, and optionally an inner VID. The first matching rule in that direction terminates classification. Unmatched traffic keeps its tags, and an empty ruleset retains the all-service-VLAN passthrough behavior. Rules support 802.1Q and 802.1ad tags, including priority-tagged VID 0; VID 4095 is rejected.

A rule can change the outer VID, remove the outer tag, change an inner VID while retaining the outer tag, remove the outer tag and change the remaining VID, or add an outer tag. QinQ here means two stacked tags on each frame. Several inner VLANs within one outer service can have separate rules, or a rule with an empty inner VID can remove the common outer tag from all of them. Three-tag frames do not match the one-tag or two-tag selectors.

For example, a downstream single-tag rule can map provider VLAN 100 to local VLAN 20. Its upstream counterpart matches local VLAN 20 and changes it to 100. A downstream double-tag rule matching outer 100 and any inner VID can remove outer 100 and expose all customer VLANs. Another rule can match outer 100 and inner 20, change only the inner VID to 30 and retain outer 100. Direction is explicit: removing a tag loses information, so the interface does not invent a reverse mapping. Add an upstream rule with the desired outer VID, TPID and priority when re-encapsulation is required.

Changing a VID retains that tag's PCP and DEI. Removing an outer tag preserves the complete remaining inner tag. An added outer tag uses the configured PCP and DEI 0; it does not recover the removed tag's original priority. The packet laboratory compares whole frames, including every PCP/DEI combination for inner rewrites and examples of several customer VLANs, unmatched traffic and deeper stacks.

## Router and OMCI service configuration

Each rule can match any Ethernet destination, an IPv4 multicast MAC address or
an IPv6 multicast MAC address. For a multicast service arriving on a tagged
VLAN, select the downstream direction and the multicast destination, match
the incoming VID and enter the local VID. An upstream rule can translate group
reports from the local VLAN back to the service VLAN. These rules select and
retag Ethernet frames. Group membership continues to follow the existing
bridge and operator provisioning.

The rules attach to GPON service ingress and egress on `gpon0`. In router mode they run before local VLAN demultiplexing and before transmitted frames reach the GPON driver. A local PPPoE interface can therefore use VLAN 20 while the provider uses VLAN 100. In passthrough mode the same hooks surround the CPU bridge. They do not modify the dedicated OMCC path, GPON credentials or an OLT's managed entities.

The Identity and optics page separately exposes the provider-facing GPON service VLAN used by the OMCI model. When translation changes the outer provider VID, set this field to that provider VID; the WAN device remains the local VID. Empty retains automatic selection from the WAN device, and 0 requests untagged service. The upstream driver selects an available service GEM from the frame's resulting outer VID. No local rule can create a GEM or T-CONT that the OLT has not provisioned.

VEIP and PPTP Ethernet UNI are different OMCI termination points, not different VLAN packet formats. Both inventories are present in the inherited ONU model, and the local translation rules operate on their common delivered Ethernet service path. They do not require switching the ONU model to VEIP or rewriting the association pointer. G.988 ME 171 association types 2 and 10 identify PPTP Ethernet UNI and VEIP respectively, as specified in [G.988 with Amendment 2 (2025)](https://www.itu.int/rec/T-REC-G.988-202505-I!Amd2/en). This architecture is independent of the association type; registration and traffic with real OLT profiles of both types still require hardware qualification. The inherited ME 171 ASIC installer continues to report unsupported operations; these explicitly configured CPU rules are not a claim of automatic hardware implementation of every OLT VLAN treatment. The [standards review](STANDARDS-REVIEW.md) separates local packet tests from automatic OMCI provisioning and profile qualification.

## Implementation and failure behavior

The implementation uses Linux flower classification and VLAN actions, with the standard extended pedit action for the inner TCI. A small iproute2 parser extension names the in-payload TCI relative to the MAC header. Normalizing the outer tag into skb metadata first makes the inner field location consistent on receive and transmit. Only the VID bits are writable through the generated inner-rewrite action; no transport payload or checksum is changed. The [iproute2 VLAN action documentation](https://github.com/iproute2/iproute2/blob/main/man/man8/tc-vlan.8) describes pop, push and modify, while [pedit](https://github.com/iproute2/iproute2/blob/main/man/man8/tc-pedit.8) supplies the masked packet update.

The HG1 policy validates the complete request before stopping networking. It reserves tc chain 4094 and the entry at priority 49152, handle 1, in each direction on `gpon0`, leaving other chains and the root qdisc intact. Configuration failures restore the previous active translation batch before restarting the network. If restoration fails, networking stays stopped. Do not use those reserved tc identifiers for separate custom rules.

Any enabled translation rule forces the switch's tag-preserving CPU path and disables both software and hardware flow offload. This prevents accelerated traffic from skipping translation. The saved acceleration preference returns when all rules are disabled. QinQ translation is not advertised as an L34 hardware feature. The firmware's 32 MiB RAM limit and sustained translation throughput still need measurement on HG1.
