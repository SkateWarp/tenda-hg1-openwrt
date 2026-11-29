# Copper Ethernet benchmark

This Windows x64 tool measures the existing isolated, single-port copper fixture. The PC presents the LAN client on VLAN 3901 and the PPPoE access concentrator on VLAN 3902. The generator uses the same fixed MAC addresses, IPv4 addresses, TCP ports, 1,452-byte test payload and three-second interval as the original measurement. Its four lanes can run in parallel in one direction. It uses an explicitly selected Ethernet GUID for both Npcap handles. [Original benchmark](../../reports/pppoe-throughput-20261118/README.md)

## Build and preview

From this directory, use the 64-bit .NET Framework C# compiler on Windows. The list command displays the GUID, operational state, Windows name and description for each enumerated Ethernet adapter. Virtual Ethernet adapters can also appear. Match the physical bench port by its Windows name and description. Preview works before installing Npcap and reports the proposed run and five deterministically numbered frame hashes.

```powershell
$csc = "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
& $csc /nologo /unsafe /optimize+ /platform:x64 /out:NativePaced.exe NativePaced.cs BenchAdapter.cs

.\NativePaced.exe --list
$labNic = Read-Host 'Enter the GUID of the isolated Ethernet port'
.\NativePaced.exe --preview --nic $labNic up 200 1 0 test 256
```

The preview arguments after the GUID are direction, target Mbit/s per lane, PPPoE session ID, lane number, test kind and transmit batch size. The session ID of 1 in the example is synthetic. The preview's deterministic nonce supports byte-for-byte comparisons between adapters. A live run keeps the original per-run nonce, rate calculation and wire format. Both commands return before loading Npcap.

## Existing measurement controller

A live run requires the configured diagnostic router, the lab PPPoE session, Npcap access to the selected adapter and the original two-VLAN test topology. The CLI accepts transmission only through `--send --nic GUID`. Its positional arguments are the same as preview, with the controller's UTC start time in milliseconds inserted between the lane number and the test kind. The selected adapter must be up and the start time must be within the next 15 seconds. No adapter is selected implicitly. Listing a Windows interface does not test Npcap driver access or VLAN handling.

To use the original WSL rate controller, apply `legacy-pacer.patch` in a copy of the archived bench directory that contains `src/paced.py`. The original file has SHA-256 `a2bedb132675107c26647f075f4c22c9c4414cc89a6f25ecfb2ff9b797f1a757`. Set `HG1_BENCH_NIC` to the selected Windows GUID and `HG1_BENCH_EXE` to the WSL path of the newly built executable. The controller passes the same GUID and start time to every lane. Invoking the controller script for the unused-VLAN calibration also requires its explicit `--send` argument. The optional legacy narrow-filter experiment uses a different executable and was outside this port.

## Live TCP relay

`SpeedLink.exe` connects the existing WSL client and access concentrator to the physical Ethernet port. Build it beside the numbered-frame generator and check the choice on the selected Windows PC.

```powershell
& $csc /nologo /unsafe /optimize+ /platform:x64 /out:SpeedLink.exe SpeedLink.cs BenchAdapter.cs
.\SpeedLink.exe --list
.\SpeedLink.exe --preview --nic $labNic
```

Preview reports the selected GUID and both VLANs. The fixture needs WSL2 with Windows interoperability, raw Ethernet access inside WSL, its existing `hs18lan` and `hs18wan` peers, and Npcap permission on the Windows port. The reference addresses, Ethernet admission filters and length-prefixed binary streams are the same as in the original instrument. Reference traffic between the designated 198.18 endpoints returns to WSL on the opposite VLAN. The relay can carry real TCP in both directions. Measuring simultaneous demand also requires an iperf3 workload and receiver-side results for each direction.

In a copy of the archived bench directory, apply `legacy-speedlink-relay.patch` with `git apply` and replace `src/host_link.py` with the file provided here. Build the WSL bridge with `cc -O2 -pthread src/relay.c -o bin/relay`. Set `HG1_BENCH_NIC` in WSL to the Windows GUID and use the same value for the metadata check and bridge. Run the following command inside the prepared WSL test fixture, with `relay_exe` pointing to the built Windows executable in WSL syntax and `job_dir` pointing to a fresh Windows-accessible directory.

```sh
bin/relay "$relay_exe" "$HG1_BENCH_NIC" "$(wslpath -w "$job_dir/wire.ready")" &
relay_pid=$!
```

The bridge supplies binary stdin and stdout, then requests the explicit Windows relay mode. The readiness file appears after both Npcap handles have opened and the filter is installed. Use a new job directory every time. The relay deletes its own marker on exit. Stop this bridge with `kill -TERM "$relay_pid"` and `wait "$relay_pid"` from the owning shell. Each job also owns the iperf3 server processes that it starts. The archived TCP measurement uses port 29100 in its server namespace and port 29101 for its reference server. Release those jobs before reusing their ports. The Windows relay itself opens Ethernet capture handles.

The two live tools were qualified here using offline framing and real Windows adapter enumeration. Link speed, Npcap permission, host VLAN offload behavior and delivered throughput still require a physical run on the chosen host. [Relay qualification](../../reports/pppoe-throughput-adapter/speedlink-qualification.json)

## Offline verification

The verification fixture loads the archived executable only to obtain its original frame template. Python independently constructs the Ethernet, PPPoE, IPv4 and TCP headers, payload and checksums. The fixture compares the complete frame digests with the compiled preview, and checks that listing and previewing never loaded the Windows capture libraries. The pinned executable digest must match the original `NativePaced.exe`. Run from this directory, with `$legacy` set to the archived executable path.

```powershell
& $csc /nologo /optimize+ /platform:x64 /out:PreviewProbe.exe tests\PreviewProbe.cs
python tests\verify_preview.py .\NativePaced.exe .\PreviewProbe.exe $legacy
```

The recorded test covered 32 previews and 160 frame digests. Selecting two different local adapters produced identical sample frames. The controller test used four mock processes and a common start time. It sent zero test frames. [Qualification receipt](../../reports/pppoe-throughput-adapter/qualification.json)

The relay fixture drives the production frame handlers with in-memory inputs and sinks. On Windows, these commands cover both VLANs, queue headers, partial pipe reads, reconstructed VLAN tags, the in-memory reference path and job cleanup. They also check that preview leaves Npcap unloaded.

```powershell
& $csc /nologo /unsafe /optimize+ /platform:x64 /main:SpeedLinkFrames /out:SpeedLinkFrames.exe tests\SpeedLinkFrames.cs SpeedLink.cs BenchAdapter.cs
python tests\verify_speedlink.py .\SpeedLink.exe .\PreviewProbe.exe .\SpeedLinkFrames.exe
```

On Linux, run `python3 tests/verify_wsl.py /path/to/archived/src` from this directory. It verifies the archived inputs, builds the bridge, and checks its arguments and failure cleanup using inert file descriptors. It also checks the physical-link report with simulated single- and multiple-adapter PowerShell results.
