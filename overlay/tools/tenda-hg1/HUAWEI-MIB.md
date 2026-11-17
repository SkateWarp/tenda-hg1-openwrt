# Huawei managed-entity inspection

This note records the initial descriptor inspection. The pinned OpenXpon source enabled `CONFIG_OLT_HUAWEI` and defined classes 350 and 65427. The HG1 implementation now provides classes 350, 370 and 373 in its optional Huawei profile. The profile uses the widths measured from Tenda's registration metadata. Module release 3 initializes ME 373 with the factory description observed in Tenda V21, V22 and V26. The configured Equipment ID, Vendor ID and serial continue to use their own fields. The byte comparison and model tests are recorded in the factory description report.

[realtek-libohwtc at d80b6762](https://github.com/tripleoxygen/realtek-libohwtc/tree/d80b6762c3a5bb948f5c331b840e5621b4664a2f) registers SDK feature `0x14` with a handler that returns success. Its README requires the vendor managed-entity libraries. It enables code already present in that SDK; it does not supply a portable implementation of the entities. Both local Tenda 2021 and 2026 firmware extractions contain `mib_Me350.so`, `mib_Me370.so` and `mib_Me373.so`.

[vendor_mib_probe.py](vendor_mib_probe.py) loads each big-endian MIPS32 library into Unicorn memory, resolves its local and global GOT entries and executes `mibTable_init`. The adapters implement only memory operations and the observed SDK registration calls. Unknown imports, unsupported relocations, unexpected callbacks and execution limits fail the probe. It does not load the vendor SDK on the host, call a device driver, or communicate with the ONT. The resulting report identifies the input library by SHA-256.

All six initializers registered a table when feature `0x14` was available and returned 1 without registering when it was unavailable. Each entity's metadata matched between the two firmware versions. The reported widths below exclude the two-byte entity identifier and are the initializer's declared attribute widths, not a captured OMCI reply.

| Class | Declared attribute widths, in order | SDK row size | Operation bitmap |
| --- | --- | --- | --- |
| 350 | 4, 2, 2, 2, 2, 2, 1, 4, 3, 1, 1, 1, 1, 4, 6, 2 | 48 bytes | `0x300` |
| 370 | 2, 4, 4 | 16 bytes | `0x300` |
| 373 | 1, then fifteen attributes of 25 bytes | 400 bytes | `0x300` |

The registration metadata marks the identifier with access word 1 and the remaining attributes with access word 3. Padding and string terminators in the SDK's in-memory row must not be mistaken for wire payload. In particular, another reference's generated C rows allocate 26 bytes for class-373 string storage, whereas the Tenda initializer declares a width of 25. The probe preserves both the type and all six trailing metadata words so those interpretations can be checked against the serialization code.

The pinned OpenXpon class-350 descriptor declares widths `1, 1, 1, 1, 2, 4, 2, 2, 2, 2, 2, 2, 4, 4, 6, 4`. It returns fixed capability values and does not implement the same mutable state as these vendor libraries. Changing those widths alone would still leave reset state, instance inventory, Get/Set processing, failure results and effects on traffic management unresolved. A compatibility module needs those behaviors to agree before it can expose the entities to the OLT. Capabilities should describe the implemented device rather than copy the claims of a different model.

Reproduce the initializer inspection in a Python environment with `unicorn==2.1.4` and `pyelftools==0.32`, supplying a legally available local firmware extraction. Run `python vendor_mib_probe.py /path/to/mib_Me350.so --output me350.json`, then repeat with `--feature-disabled` and the other two libraries. No firmware library, subscriber identity or unit calibration is distributed with this repository. These results do not establish physical Huawei interoperability, and the probe does not exercise the reset or update callbacks.
