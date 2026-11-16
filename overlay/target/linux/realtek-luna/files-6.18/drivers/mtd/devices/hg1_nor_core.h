/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HG1_NOR_H
#define HG1_NOR_H
#ifdef __KERNEL__
#include <linux/types.h>
#ifndef UINTPTR_MAX
#include <linux/limits.h>
#endif
#else
#include <stddef.h>
#include <stdint.h>
#endif

#define HG1_NOR_SIZE 0x00800000u
#define HG1_NOR_PAGE 256u
#define HG1_NOR_SECTOR 4096u
#define HG1_NOR_BOOT_END 0x00076000u /* Boot, both environments and factory config. */

/* One complete CS0 transaction. Exactly one of transmit/receive may be set;
 * neither is needed for a command without data. Address length is 0 or3.
 * The transport must release CS on every outcome and return only after its
 * bounded hardware transfer has completed. No resident loader services. */
struct hg1_nor_bus {
    int (*transfer)(void *context, uint8_t command, unsigned address_bytes,
                    unsigned dummy_bytes,
                    uint32_t address, const uint8_t *transmit,
                    uint8_t *receive, size_t size);
    void *context;
};
enum hg1_nor_error {
    HG1_NOR_OK = 0, HG1_NOR_ARGUMENT,
    HG1_NOR_IO, HG1_NOR_TIMEOUT,
    HG1_NOR_ID, HG1_NOR_PROTECTED,
    HG1_NOR_BOUNDS, HG1_NOR_ALIGNMENT,
    HG1_NOR_NEEDS_ERASE, HG1_NOR_WRITE_ENABLE,
    HG1_NOR_READBACK, HG1_NOR_UNINITIALIZED,
    HG1_NOR_SUSPENDED
};
enum hg1_nor_profile {
    HG1_NOR_BY25Q64_READ_ONLY = 0,
    HG1_NOR_BY25Q64AS = 1,
    HG1_NOR_BY25Q64ES = 2,
    HG1_NOR_BY25Q64_SFDP = 3 /* Select AS/ES only after complete SFDP validation. */
};
struct hg1_nor {
    struct hg1_nor_bus bus;
    uint32_t write_begin, write_end;
    uint32_t poll_budget;
    enum hg1_nor_profile profile;
    unsigned ready;
};

enum hg1_nor_program_phase {
    HG1_NOR_PROGRAM_VALIDATE = 0,
    HG1_NOR_PROGRAM_READ_BEFORE,
    HG1_NOR_PROGRAM_CHECK_BITS,
    HG1_NOR_PROGRAM_ENABLE,
    HG1_NOR_PROGRAM_TRANSFER,
    HG1_NOR_PROGRAM_WAIT,
    HG1_NOR_PROGRAM_READ_AFTER,
    HG1_NOR_PROGRAM_COMPARE,
    HG1_NOR_PROGRAM_COMPLETE
};

/* No flash contents. possible_mutation is set after write enable, just before
 * attempting the PP exchange. A transport may still refuse before issuing any
 * clocks. On error the caller must conservatively retire the attempted extent;
 * this does not mean verified bytes or success. The bit also stays set after
 * a successful program; callers must check the returned error. */
struct hg1_nor_program_result {
    enum hg1_nor_program_phase phase;
    enum hg1_nor_error error;
    unsigned possible_mutation;
};

/* HG1 checked protocol core. SFDP selection admits only the documented AS/ES
 * profiles after RDID, table, density and variant validation. It sends no status
 * writes and will not clear protection. Caller serializes every operation and
 * supplies bounded command waits and fresh-status flash-busy deadlines in
 * transfer(), in addition to poll_budget. Task scheduling is not a busy sample.
 * Write windows must exclude boot, redundant environments and factory data.
 * A successful probe identifies a protocol; it is not physical qualification.
 */
enum hg1_nor_error hg1_nor_probe(struct hg1_nor *nor,
    const struct hg1_nor_bus *bus, enum hg1_nor_profile profile,
    uint32_t write_begin,
    uint32_t write_end, uint32_t poll_budget);
enum hg1_nor_error hg1_nor_read(struct hg1_nor *nor,
    uint32_t offset, uint8_t *destination, size_t size);
/* One page at most, never crossing a page boundary. Existing zero bits may
 * not become one. Exact PIO readback is mandatory after every program. */
enum hg1_nor_error hg1_nor_program_page(struct hg1_nor *nor,
    uint32_t offset, const uint8_t *source, size_t size);
enum hg1_nor_error hg1_nor_program_page_report(struct hg1_nor *nor,
    uint32_t offset, const uint8_t *source, size_t size,
    struct hg1_nor_program_result *result);
/* Sector-aligned extent in the allowed window. Each sector is erased and
 * verified before continuing. A failure may leave partial mutation; callers
 * must use a transaction and may not infer success from previous sectors. */
enum hg1_nor_error hg1_nor_erase(struct hg1_nor *nor,
    uint32_t offset, size_t size);
#endif
