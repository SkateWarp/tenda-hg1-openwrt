# Numbered-frame Ethernet benchmark

This Windows x64 tool measures the existing isolated, single-port copper fixture. The PC presents the LAN client on VLAN 3901 and the PPPoE access concentrator on VLAN 3902. The generator uses the same fixed MAC addresses, IPv4 addresses, TCP ports, 1,452-byte test payload and three-second interval as the original measurement. Its four lanes can run in parallel in one direction. It uses an explicitly selected Ethernet GUID for both Npcap handles. [Original benchmark](../../reports/pppoe-throughput-20261118/README.md)

## Build and preview

From this directory, use the 64-bit .NET Framework C# compiler on Windows. The list command displays the GUID, operational state, Windows name and description for each enumerated Ethernet adapter. Virtual Ethernet adapters can also appear. Match the physical bench port by its Windows name and description. Preview works before installing Npcap and reports the proposed run and five deterministically numbered frame hashes.

```powershell
$csc = "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
& $csc /nologo /unsafe /optimize+ /platform:x64 /out:NativePaced.exe NativePaced.cs

.\NativePaced.exe --list
$labNic = Read-Host 'Enter the GUID of the isolated Ethernet port'
.\NativePaced.exe --preview --nic $labNic up 200 1 0 test 256
```

The preview arguments after the GUID are direction, target Mbit/s per lane, PPPoE session ID, lane number, test kind and transmit batch size. The session ID of 1 in the example is synthetic. The preview's deterministic nonce supports byte-for-byte comparisons between adapters. A live run keeps the original per-run nonce, rate calculation and wire format. Both commands return before loading Npcap.

## Existing measurement controller

A live run requires the configured diagnostic router, the lab PPPoE session, Npcap access to the selected adapter and the original two-VLAN test topology. The CLI accepts transmission only through `--send --nic GUID`. Its positional arguments are the same as preview, with the controller's UTC start time in milliseconds inserted between the lane number and the test kind. The selected adapter must be up and the start time must be within the next 15 seconds. No adapter is selected implicitly. Listing a Windows interface does not test Npcap driver access or VLAN handling.

To use the original WSL rate controller, apply `legacy-pacer.patch` in a copy of the archived bench directory that contains `src/paced.py`. The original file has SHA-256 `a2bedb132675107c26647f075f4c22c9c4414cc89a6f25ecfb2ff9b797f1a757`. Set `HG1_BENCH_NIC` to the selected Windows GUID and `HG1_BENCH_EXE` to the WSL path of the newly built executable. The controller passes the same GUID and start time to every lane. Invoking the controller script for the unused-VLAN calibration also requires its explicit `--send` argument. The optional legacy narrow-filter experiment uses a different executable and was outside this port.

This change covers the numbered-frame instrument. The live TCP iperf3 benchmark uses `SpeedLink` and its own NIC binding, WSL namespaces, root access, PPPoE concentrator and router setup. A mixed-direction measurement and a fresh transfer on the relay PC require separate qualification.

## Offline verification

The verification fixture loads the archived executable only to obtain its original frame template. Python independently constructs the Ethernet, PPPoE, IPv4 and TCP headers, payload and checksums. The fixture compares the complete frame digests with the compiled preview, and checks that listing and previewing never loaded the Windows capture libraries. The pinned executable digest must match the original `NativePaced.exe`. Run from this directory, with `$legacy` set to the archived executable path.

```powershell
& $csc /nologo /optimize+ /platform:x64 /out:PreviewProbe.exe tests\PreviewProbe.cs
python tests\verify_preview.py .\NativePaced.exe .\PreviewProbe.exe $legacy
```

The recorded test covered 32 previews and 160 frame digests. Selecting two different local adapters produced identical sample frames. The controller test used four mock processes and a common start time. It sent zero test frames. [Qualification receipt](../../reports/pppoe-throughput-adapter/qualification.json)
