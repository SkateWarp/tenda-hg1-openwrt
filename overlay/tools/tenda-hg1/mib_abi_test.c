// SPDX-License-Identifier: GPL-2.0-only
/* Compile the shared UAPI with both real Linux user ABIs. */
#include <stddef.h>
#ifdef HG1_KERNEL_UAPI
#include <asm/ioctl.h>
#else
#include <sys/ioctl.h>
#endif
#include "gpon_omci_mib_abi.h"

_Static_assert(sizeof(unsigned int) == 4, "UAPI requires 32-bit unsigned int");
_Static_assert(GPON_MIB_ABI_VERSION == 1, "Existing profile version");
_Static_assert(GPON_MIB_TABLE == 4, "Existing table action must not be shadowed by an ioctl");
_Static_assert(sizeof(struct gpon_mib_rule) == 12, "Existing rule size");
_Static_assert(offsetof(struct gpon_mib_rule, reserved) == 10, "Existing rule offsets");
_Static_assert(offsetof(struct gpon_mib_profile, rules) == 8, "Existing profile prefix");
_Static_assert(sizeof(struct gpon_mib_profile) == 1544, "Existing profile size");
_Static_assert(sizeof(struct gpon_mib_query) == 272, "Existing query size");
_Static_assert(offsetof(struct gpon_mib_query, value) == 16, "Existing query offsets");
#ifdef HG1_KERNEL_UAPI
_Static_assert(_IOC_NR(GPON_MIB_QUERY) == 0x42 && _IOC_SIZE(GPON_MIB_QUERY) == 272,
	       "Existing query command");
_Static_assert(_IOC_NR(GPON_MIB_CHECK) == 0x43 && _IOC_SIZE(GPON_MIB_CHECK) == 12,
	       "Existing check command");
#endif
_Static_assert(sizeof(struct gpon_mib_dump_entry) == 12, "Metadata entry");
_Static_assert(offsetof(struct gpon_mib_dump, entries) == 24, "Explicit metadata prefix");
_Static_assert(sizeof(struct gpon_mib_dump) == 792, "Metadata command size");
_Static_assert(offsetof(struct gpon_mib_snapshot, value) == 32, "Snapshot prefix");
_Static_assert(sizeof(struct gpon_mib_snapshot) == 4128, "Snapshot command size");
#ifdef HG1_KERNEL_UAPI
_Static_assert(_IOC_NR(GPON_MIB_DUMP) == 0x44 && _IOC_SIZE(GPON_MIB_DUMP) == 792,
	       "Metadata command encodes its full size");
_Static_assert(_IOC_NR(GPON_MIB_SNAPSHOT) == 0x45 && _IOC_SIZE(GPON_MIB_SNAPSHOT) == 4128,
	       "Snapshot command fits the actual architecture ioctl size bits");
#endif
/* Match the real kernel and libc encodings, including MIPS IOW direction. */
_Static_assert(GPON_MIB_QUERY == 0xc1106f42U, "Query encoding");
_Static_assert(GPON_MIB_DUMP == 0xc3186f44U, "Dump encoding");
_Static_assert(GPON_MIB_SNAPSHOT == 0xd0206f45U, "Snapshot encoding");
#ifdef HG1_MIPS_ABI
_Static_assert(GPON_MIB_CHECK == 0x800c6f43U, "MIPS check encoding");
#else
_Static_assert(GPON_MIB_CHECK == 0x400c6f43U, "Native check encoding");
#endif
#ifdef HG1_MIPS_ABI
_Static_assert(__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__, "Actual target endian");
_Static_assert(sizeof(void *) == 4, "Actual target pointer width");
#endif
