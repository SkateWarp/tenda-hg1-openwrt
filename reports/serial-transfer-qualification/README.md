# Serial transfer on the HG1

The HG1 received the complete signed RAM image over its serial console while running Linux. The target verified all 1,856,856 bytes by length and SHA-256. An earlier two-way test checked arbitrary binary data over the same physical path. OEM bootloader acceptance and execution of this image remain unverified.

## Raw binary round trip under Linux

A 32-bit big-endian MIPS probe ran from the HG1’s tmpfs on the existing serial console. The host checked the staged executable’s digest before starting it. The probe saved the terminal settings, selected raw mode at the existing line speed, and restored the settings on exit. For each of 64 blocks the HG1 sent 1,024 bytes, the host compared them to an independently generated pattern, and the HG1 compared the returned bytes with the original block.

All 64 blocks matched over the physical path in 14.887 seconds, for 65,536 payload bytes each way. Every block exercised all 256 octet values. The ten-byte suffix deliberately included NUL, CR, LF, adjacent 0xff bytes, XON, XOFF, SUB, EOT and CAN. The SHA-256 of the concatenated blocks was `1fcd95a59018e685856bcef218ffa112e5421369898f438bdbd253121ee0edb4`. The elapsed time includes the alternating exchanges. [Raw test results](raw-results.json)

On a host pseudo-terminal the clean test produced the same digest. Flipping one bit in the fourth returned block stopped the probe after three matched blocks. An independent rerun checked that both exits restored the original terminal settings. To reproduce the two host controls, run `python3 verify-raw-pty.py` on Linux with a C compiler available. The replay creates a temporary PTY and uses no network connection. [Probe source](raw-tty.c) · [Host replay](verify-raw-pty.py)

## Upstream U-Boot receiver on the host

The host ran the upstream U-Boot v2011.12 YMODEM receiver with a local POSIX adapter for serial input, output and timing. The receiver source and header match the tagged upstream files byte for byte. The sender was the binary `sb` from Debian’s amd64 `lrzsz` package, version `0.12.21-10`, in YMODEM binary mode with 1 KiB blocks. A local PTY and TCP loopback connected the two endpoints. [Upstream receiver](https://github.com/u-boot/u-boot/blob/cba9a894fdb1cb49b60fcd1d1d6919cbd7995dd5/common/xyzModem.c) · [Receiver header](https://github.com/u-boot/u-boot/blob/cba9a894fdb1cb49b60fcd1d1d6919cbd7995dd5/include/xyzModem.h)

The source file was the signed 1,856,856-byte RAM image. Both reconstructed files matched it byte for byte, with SHA-256 `18f24b74a85a4af928ca49d5edfdf5d1cbfe96d54b00da017e13257d149b5f4e` and file CRC-32 `978b5098`. Independent verification of the source image’s detached signature succeeded. YMODEM used a separate per-block CRC during transfer.

| Host run | One-kilobyte STX frames | Short SOH frames | Receiver retries | Sender bytes |
| --- | ---: | ---: | ---: | ---: |
| Clean comparison | 1,813 | 5 | 2 | 1,866,243 |
| One bit corrupted in transit | 1,814 | 5 | 3 | 1,867,272 |

Corrupting a data byte in the first STX block added one receiver retry and exactly 1,029 sender bytes, the wire size of one framed 1 KiB block. Both runs reported zero CAN packets. The two retries in the clean comparison are included in the receiver’s own count. This host comparison exercises the upstream receiver implementation and its handling of the injected error. [Host protocol results](host-ymodem.json)

## Full image transfer to the HG1

The same host sender transferred the image to a MIPS build of the upstream receiver running from tmpfs on the HG1. The sender exited successfully. The target then measured the file length and SHA-256 with its own tools. Both values matched the signed source. The host computed CRC-32 `978b5098` on the source file.

The physical transfer took 265.034 seconds. The host sent 1,866,243 protocol bytes and the receiver counted five SOH frames, 1,813 STX frames, zero CAN packets and two retries. These counters exactly match the clean host comparison. The temporary receiver and the received image were removed. The ONT stayed in Linux throughout, with its flash and bootloader untouched. [Physical transfer receipt](physical-ymodem.json)
