# Capturing the first failure of the upstream transmission gate

The first r7 RAM trial on the HG1 reported O7, a gate fault and EIO. Several code paths set the same fault flag. When the driver reports both `loss_tx_inhibit` and `loss_tx_inhibit_external`, it is reporting its record of gate ownership. These fields cannot establish the level at the optical transmitter. [First run on the physical HG1](../gpon-r7-physical-ram.json)

The diagnostic module records the first failed check while the driver holds the gate lock. It retains the constructor phase, the masked values before and after a protected register write, or the value or error returned by a GPIO operation. It uses values already read to make the gate decision. Subsequent errors preserve the first record until module removal. The health file also exposes the optical initialization error separately from the EIO summary. [Optional diagnostic patch for a prepared r7 tree](first-fault.patch)

The signed production module was reproduced byte for byte before building the diagnostic. The diagnostic has the same kernel ABI and 170 resolved imports. Separate injections reproduced the r7 status with a failed register readback and with a failed GPIO readback. The host and big-endian MIPS fixtures distinguished the two and retained the first error after a second fault. The tests also cover a healthy external hold and an ordinary driver-owned hold. [Module hashes and ABI](build.json) · [Fixture results](register-tests.json)

To run the host check, apply the diagnostic patch to a prepared source tree and supply the path to that tree to the fixture.

```sh
python3 tools/test_luna_loss_gate.py /path/to/prepared-openwrt --require-first-cause
```
