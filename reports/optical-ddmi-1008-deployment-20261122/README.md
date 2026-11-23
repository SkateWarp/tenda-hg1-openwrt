# Optical temperature reads at 1.008 MHz

The r15 optical module selects I2C divider register 30 for the passive DDMI temperature registers 0x302 through 0x304. The controller's nominal 31.25 MHz parent clock divided by 31 gives 1.008 MHz. This matches the original firmware's divider. Startup and all other optical bus operations use their established rates.

When a fast transfer fails, the driver records the fault and applies its optical safe stop. The 1008 kHz profile stays selected through the fault for subsequent reads. Native tests and big-endian MIPS QEMU covered the divider value, the timeout, the safe stop, and a subsequent start with the same rate and the previous fault recorded. The prior hardware sweep measured successful reads at this divider with the fibre disconnected. [Hardware sweep](https://github.com/SkateWarp/tenda-hg1-openwrt/tree/c29f31a00a3dd16b738a87ab9e4573b4aae858a7/reports/optical-ddmi-over-1mhz-20261122)

The verified package updater wrote r15 to the NOR JFFS2 overlay. It replaced one package in an installed set of 124. A fresh settings archive and a signed copy of the previous r10 package were verified. All 18 checked configuration files matched their preflight hashes. All six firmware and factory region hashes matched the preflight, including stock U-Boot, its environments, calibration, the kernel and the SquashFS base. The optical module's SHA-256 was checked before and after reboot.

After the serial console showed a new NOR boot, the device reached O1 with loss of signal and transmit inhibition. At the configured rate it completed 8 observed diagnostic cycles and 120 temperature register reads with zero reported I2C errors. The mean timed read was 200.33 microseconds. All five diagnostic channels remained valid. Optical registration, OMCI and traffic await the live fibre test.

The signed APK SHA-256 is 89211aa6a265d7b93629f03c75ce7142c68e7ec3c6085cdb47970ca683c99b00. An independent build from 435 pinned source records reproduced the module byte for byte.
