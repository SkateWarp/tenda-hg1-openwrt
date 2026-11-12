/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef INDEPENDENT_TEST_NOR_FIXTURE_H
#define INDEPENDENT_TEST_NOR_FIXTURE_H

#include "hg1_nor_core.h"

/* One shared, test-only bus instance. Attach replaces its previous connection
 * and preserves every byte in the caller's exact 8 MiB buffer. The synthetic
 * AS identity/SFDP enables only the test window [0x76000,0x7a000).
 * The caller must retain the buffer for the duration of its fixture use.
 * This helper provides no physical hardware qualification or access. */
enum hg1_nor_error independent_test_nor_attach(
    struct hg1_nor *nor, uint8_t *flash, size_t size);

/* Fail the Nth future bus transaction before it has any effects: 1 means the
 * next transaction; 0 disables the fault. Counting starts at this call, after
 * attach/probe transactions. The driver's normal IO handling revokes readiness.
 * A new attachment also clears the fault. */
void independent_test_nor_fail_after(unsigned commands);
/* Exact complete opaque model span for provider ownership exclusions. */
void independent_test_nor_context(const void **pointer, size_t *size);

#endif
