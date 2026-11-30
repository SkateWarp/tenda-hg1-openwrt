# R21 half-bridge throughput on VLAN 100

A wired client using the HG1's PPPoE half-bridge measured **50 Mbit/s down and 10 Mbit/s up** with OMCC version `0x80`. After the ONU registered with version `0x86`, the client measured **about 45 Mbit/s down and 64 Mbit/s up**. These are the tester's reported end-to-end results on a physical GPON connection. The HG1 reported O5 and an active half-bridge at both measurement points. A separate lease check confirmed that the wired client received the PPP address.

| OMCC version | Client download | Client upload | ME 280 instance 1, CIR and PIR | Decimal rate for each field |
| --- | ---: | ---: | --- | ---: |
| `0x80` | 50 Mbit/s | 10 Mbit/s | `0x00147ae1` = 1,342,177 bytes/s | 10.737416 Mbit/s |
| `0x86` | ≈45 Mbit/s | ≈64 Mbit/s | `0x09ffffdd` = 167,772,125 bytes/s | 1,342.177 Mbit/s |

The committed information rate (CIR) and peak information rate (PIR) had identical values within each profile. Each rate in the last column is the corresponding byte rate multiplied by eight and divided by one million. The association read from the GEM port network connection termination point (CTP) is specifically its **upstream** traffic descriptor pointer. [ITU-T G.988, §§9.2.3 and 9.2.12](https://www.itu.int/rec/T-REC-G.988-202211-I/en)

## How VLAN 100 reached the upstream descriptor

With `0x80`, the VLAN filter (ME 84, instance 1) contained VID 100. The corresponding bridge port (ME 47, instance 1) had termination point type 5 and pointed directly to GEM interworking termination point 1 (ME 266). With `0x86`, the VLAN filter moved to ME 84 instance 3 and its forwarding operation read `0x10`. Bridge port 3 then reported type 3 and pointed to IEEE 802.1p mapper 1 (ME 130). The mapper's priority-zero pointer selected GEM interworking termination point 1. The readback establishes this mapper branch. The association of a particular physical Ethernet UNI (PPTP) with the branch remains unverified. [ITU-T G.988, §§9.3.4, 9.3.10 and 9.3.11](https://www.itu.int/rec/T-REC-G.988-202211-I/en)

From the interworking termination point onward, both profiles pointed to ME 268 instance 2, with GEM Port-ID `0x0105` and upstream descriptor pointer 1. At `0x80`, the measured 10 Mbit/s upload was close to the 10.74 Mbit/s descriptor value. At `0x86`, the descriptor and measured upload both increased, while measured download was slightly lower. Since the bridge mapping also changed and the tests lack synchronized per-stage counters, these observations cannot isolate the limiting component or establish the HG1's maximum forwarding speed.

## Return to the saved configuration

The trial timer rebooted the HG1. The next serial session identified the installed r21 GPON driver and port policy 24, a JFFS2 overlay, and the saved automatic OMCC setting. The temporary configuration mount and trial directory were gone. The saved WAN protocol was disabled, and the PPPoE interface had been removed. The ONU registered in O5 with no subsequent O5 losses at readback.

The PPP interface counters advanced by approximately 148 MB received and 231 MB sent between the pre-test and post-test reads for the second profile. These totals include other client traffic during that interval. CPU sampling started after the reported speed measurement, so it cannot quantify CPU load during that measurement.
