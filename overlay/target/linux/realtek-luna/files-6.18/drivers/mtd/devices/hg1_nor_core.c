/* SPDX-License-Identifier: GPL-2.0-only
 * BY25Q64AS/ES protocol/protection contract: manufacturer's Rev2.2 tables5/6,
 * SR1/SR2 descriptions and program/erase instructions. See SPI_CONTRACT.md.
 * Adapted from the independently authored zrvboot-repo NOR core. No bootloader
 * code is installed. AS/ES selection additionally requires matching SFDP.
 */
#include "hg1_nor_core.h"
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif

static enum hg1_nor_error exchange(struct hg1_nor *nor,
    uint8_t command, unsigned address_bytes, uint32_t address,
    const uint8_t *transmit, uint8_t *receive, size_t size)
{
    if (nor->bus.transfer(nor->bus.context, command, address_bytes, 0, address,
                          transmit, receive, size)) {
        nor->ready = 0; return HG1_NOR_IO;
    }
    return HG1_NOR_OK;
}
static enum hg1_nor_error idle(struct hg1_nor *nor, uint8_t *status)
{
    uint32_t i;
    for (i = 0; i < nor->poll_budget; ++i) {
        if (exchange(nor, 0x05, 0, 0, 0, status, 1)) return HG1_NOR_IO;
        if (!(*status & 1u)) return HG1_NOR_OK;
    }
    nor->ready = 0; return HG1_NOR_TIMEOUT;
}
static enum hg1_nor_error not_suspended(struct hg1_nor *nor, uint8_t *sr2)
{
    enum hg1_nor_error error = exchange(nor, 0x35, 0, 0, 0, sr2, 1);
    if (error) return error;
    return *sr2 & 0x84u ? HG1_NOR_SUSPENDED : HG1_NOR_OK;
}
static int in_flash(uint32_t offset, size_t size)
{
    return offset <= HG1_NOR_SIZE && size <= HG1_NOR_SIZE - offset;
}
static int in_window(const struct hg1_nor *nor, uint32_t offset, size_t size)
{
    return (nor->profile == HG1_NOR_BY25Q64AS || nor->profile == HG1_NOR_BY25Q64ES) &&
        nor->write_begin >= HG1_NOR_BOOT_END &&
        nor->write_end <= HG1_NOR_SIZE && nor->write_begin <= nor->write_end &&
        offset >= nor->write_begin && offset <= nor->write_end &&
        size <= nor->write_end - offset;
}
static enum hg1_nor_error usable(struct hg1_nor *nor)
{
    return nor && nor->ready == 1 && nor->bus.transfer && nor->poll_budget &&
        nor->poll_budget <= 1048576u ? HG1_NOR_OK : HG1_NOR_UNINITIALIZED;
}
/* Normalize MIPS direct-map aliases to detect corruption of the live driver
 * object by a destination or dependence on it as mutable program input. */
static int buffer_ok(const void *pointer, size_t size, const struct hg1_nor *nor)
{
    uintptr_t a = (uintptr_t)pointer, b = (uintptr_t)nor;
    size_t n = sizeof(*nor);
    if ((!pointer && size) || size > UINTPTR_MAX - a || n > UINTPTR_MAX - b) return 0;
    if ((a < 0x80000000u && size > 0x80000000u - a) ||
        (b < 0x80000000u && n > 0x80000000u - b)) return 0;
    if (a >= 0x80000000u && a < 0xc0000000u) {
        a &= 0x1fffffffu;
        if (size > 0x20000000u - a) return 0;
    }
    if (b >= 0x80000000u && b < 0xc0000000u) {
        b &= 0x1fffffffu;
        if (n > 0x20000000u - b) return 0;
    }
    return !size || !(a < b + n && b < a + size);
}
static enum hg1_nor_error sfdp_read(struct hg1_nor *nor,
    uint32_t address, uint8_t *bytes, size_t size)
{
    if (address > 0xffffffu || size > 0x1000000u - address) return HG1_NOR_ID;
    if (nor->bus.transfer(nor->bus.context, 0x5a, 3, 1, address, 0, bytes, size)) {
        nor->ready = 0; return HG1_NOR_IO;
    }
    return HG1_NOR_OK;
}
static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static enum hg1_nor_error identify_profile(struct hg1_nor *nor)
{
    uint8_t header[8], parameter[8], word[4];
    unsigned i, basic = 0, vendor = 0;
    enum hg1_nor_profile selected = HG1_NOR_BY25Q64_READ_ONLY;
    enum hg1_nor_error error = sfdp_read(nor, 0, header, sizeof(header));
    if (error) return error;
    if (memcmp(header, "SFDP", 4) || header[4] != 0 || header[5] != 1 ||
        header[6] > 7 || header[7] != 0xff) return HG1_NOR_ID;
    for (i = 0; i <= header[6]; ++i) {
        uint32_t pointer;
        error = sfdp_read(nor, 8u + i * 8u, parameter, sizeof(parameter));
        if (error) return error;
        pointer = (uint32_t)parameter[4] | (uint32_t)parameter[5] << 8 |
                  (uint32_t)parameter[6] << 16;
        if (!parameter[3] || (pointer & 3u) || pointer < 8u * (header[6] + 2u) ||
            (uint32_t)parameter[3] * 4u > 0x1000000u - pointer)
            return HG1_NOR_ID;
        if (parameter[0] == 0 && parameter[7] == 0xff) {
            if (basic || parameter[1] != 0 || parameter[2] != 1 || parameter[3] != 9)
                return HG1_NOR_ID;
            error = sfdp_read(nor, pointer, word, sizeof(word));
            if (error) return error;
            /* Published AS BFPT DWORD1=FFF120E5: uniform 4KiB erase (01),
             * opcode20 and three-byte-only addressing (bits18:17=00). */
            if ((le32(word) & 0x0006ff03u) != 0x00002001u)
                return HG1_NOR_ID;
            error = sfdp_read(nor, pointer + 4u, word, sizeof(word));
            if (error) return error;
            if (le32(word) != 0x03ffffffu) return HG1_NOR_ID;
            basic = 1;
        } else if (parameter[0] == 0x68 && parameter[7] == 0xff) {
            if (vendor || parameter[1] != 0 || parameter[2] != 1 || parameter[3] != 3)
                return HG1_NOR_ID;
            error = sfdp_read(nor, pointer + 4u, word, sizeof(word));
            if (error) return error;
            /* Both documents share the BP/CMP table and 03/02/20 commands.
             * No status writes, reset or suspend/resume commands are used.
             * Reserved ES bit2 is conservatively treated as a suspend veto. */
            if ((le32(word) & 0xffffu) == 0xf99eu) selected = HG1_NOR_BY25Q64AS;
            else if ((le32(word) & 0xffffu) == 0xe99fu) selected = HG1_NOR_BY25Q64ES;
            else return HG1_NOR_ID;
            if (nor->profile != HG1_NOR_BY25Q64_SFDP && nor->profile != selected)
                return HG1_NOR_ID;
            vendor = 1;
        }
    }
    if (!basic || !vendor) return HG1_NOR_ID;
    nor->profile = selected;
    return HG1_NOR_OK;
}
enum hg1_nor_error hg1_nor_probe(struct hg1_nor *nor,
    const struct hg1_nor_bus *bus, enum hg1_nor_profile profile,
    uint32_t write_begin, uint32_t write_end, uint32_t poll_budget)
{
    struct hg1_nor_bus saved;
    uint8_t id[3], status;
    enum hg1_nor_error error;
    if (nor) nor->ready = 0;
    if (!nor || !bus || !bus->transfer || !poll_budget || poll_budget > 1048576u ||
        (profile != HG1_NOR_BY25Q64_READ_ONLY && profile != HG1_NOR_BY25Q64AS &&
         profile != HG1_NOR_BY25Q64ES && profile != HG1_NOR_BY25Q64_SFDP) ||
        write_begin < HG1_NOR_BOOT_END || write_end > HG1_NOR_SIZE ||
        write_begin > write_end || ((write_begin | write_end) & (HG1_NOR_SECTOR - 1u)) ||
        (profile == HG1_NOR_BY25Q64_READ_ONLY && write_begin != write_end))
        return HG1_NOR_ARGUMENT;
    saved = *bus;
    nor->bus = saved; nor->write_begin = write_begin; nor->write_end = write_end;
    nor->poll_budget = poll_budget; nor->profile = profile; nor->ready = 0;
    error = idle(nor, &status);
    if (error) return error;
    error = exchange(nor, 0x9f, 0, 0, 0, id, sizeof(id));
    if (error) return error;
    if (id[0] != 0x68 || id[1] != 0x40 || id[2] != 0x17) return HG1_NOR_ID;
    error = not_suspended(nor, &status);
    if (error) return error;
    if (profile != HG1_NOR_BY25Q64_READ_ONLY) {
        error = identify_profile(nor);
        if (error) return error;
    }
    nor->ready = 1;
    return HG1_NOR_OK;
}
enum hg1_nor_error hg1_nor_read(struct hg1_nor *nor,
    uint32_t offset, uint8_t *destination, size_t size)
{
    enum hg1_nor_error error = usable(nor);
    uint8_t status;
    if (error) return error;
    if (!buffer_ok(destination, size, nor)) return HG1_NOR_ARGUMENT;
    if (!in_flash(offset, size)) return HG1_NOR_BOUNDS;
    if (!size) return HG1_NOR_OK;
    error = idle(nor, &status);
    if (error) return error;
    error = not_suspended(nor, &status);
    if (error) return error;
    while (size) {
        size_t part = size > HG1_NOR_PAGE ? HG1_NOR_PAGE : size;
        error = exchange(nor, 0x03, 3, offset, 0, destination, part);
        if (error) return error;
        offset += (uint32_t)part; destination += part; size -= part;
    }
    return HG1_NOR_OK;
}
static int protected_range(uint8_t sr1, uint8_t sr2, uint32_t offset, size_t size)
{
    unsigned bp = (sr1 >> 2) & 7u;
    uint32_t length, begin, end;
    if (bp == 0) length = 0;
    else if (bp == 7) length = HG1_NOR_SIZE;
    else if (sr1 & 0x40u) {
        length = 4096u << (bp - 1u);
        if (length > 32768u) length = 32768u;
    } else length = 131072u << (bp - 1u);
    begin = sr1 & 0x20u ? 0 : HG1_NOR_SIZE - length;
    end = begin + length;
    if (sr2 & 0x40u) return offset < begin || offset + size > end;
    return offset < end && begin < offset + size;
}
static enum hg1_nor_error write_enable(struct hg1_nor *nor,
                                              uint32_t offset, size_t size)
{
    uint8_t sr1, sr2;
    enum hg1_nor_error error = idle(nor, &sr1);
    if (error) return error;
    error = not_suspended(nor, &sr2);
    if (error) return error;
    /* SUS1/SUS2 are separate suspend indicators. Never resume or cancel an
     * inherited operation, and never rewrite protection/QE/OTP status bits. */
    if (protected_range(sr1, sr2, offset, size))
        return HG1_NOR_PROTECTED;
    error = exchange(nor, 0x06, 0, 0, 0, 0, 0);
    if (error) return error;
    error = exchange(nor, 0x05, 0, 0, 0, &sr1, 1);
    if (error) return error;
    if ((sr1 & 3u) != 2u) {
        nor->ready = 0; return HG1_NOR_WRITE_ENABLE;
    }
    return HG1_NOR_OK;
}
static enum hg1_nor_error finish_write(struct hg1_nor *nor)
{
    uint8_t sr1;
    enum hg1_nor_error error = idle(nor, &sr1);
    if (error) return error;
    if (sr1 & 2u) {nor->ready = 0; return HG1_NOR_WRITE_ENABLE;}
    return HG1_NOR_OK;
}
enum hg1_nor_error hg1_nor_program_page_report(struct hg1_nor *nor,
    uint32_t offset, const uint8_t *source, size_t size,
    struct hg1_nor_program_result *result)
{
    uint8_t original[HG1_NOR_PAGE], staged[HG1_NOR_PAGE];
    struct hg1_nor_program_result local = {0};
    enum hg1_nor_error error = usable(nor);
    size_t i;
    if (!result) result = &local;
    memset(result, 0, sizeof(*result));
    if (error) goto out;
    if (!size || !buffer_ok(source, size, nor)) {
        error = HG1_NOR_ARGUMENT;
        goto out;
    }
    if (!in_flash(offset, size) || !in_window(nor, offset, size)) {
        error = HG1_NOR_BOUNDS;
        goto out;
    }
    if (size > HG1_NOR_PAGE || size > HG1_NOR_PAGE -
        (offset & (HG1_NOR_PAGE - 1u))) {
        error = HG1_NOR_ALIGNMENT;
        goto out;
    }
    memcpy(staged, source, size);
    result->phase = HG1_NOR_PROGRAM_READ_BEFORE;
    error = hg1_nor_read(nor, offset, original, size);
    if (error) goto out;
    result->phase = HG1_NOR_PROGRAM_CHECK_BITS;
    for (i = 0; i < size; ++i)
        if ((original[i] & staged[i]) != staged[i]) {
            error = HG1_NOR_NEEDS_ERASE;
            goto out;
        }
    if (!memcmp(original, staged, size)) goto complete;
    result->phase = HG1_NOR_PROGRAM_ENABLE;
    error = write_enable(nor, offset, size);
    if (error) goto out;
    result->phase = HG1_NOR_PROGRAM_TRANSFER;
    result->possible_mutation = 1;
    error = exchange(nor, 0x02, 3, offset, staged, 0, size);
    if (error) goto out;
    result->phase = HG1_NOR_PROGRAM_WAIT;
    error = finish_write(nor);
    if (error) goto out;
    result->phase = HG1_NOR_PROGRAM_READ_AFTER;
    error = hg1_nor_read(nor, offset, original, size);
    if (error) goto out;
    result->phase = HG1_NOR_PROGRAM_COMPARE;
    if (memcmp(original, staged, size)) {
        nor->ready = 0;
        error = HG1_NOR_READBACK;
        goto out;
    }
complete:
    result->phase = HG1_NOR_PROGRAM_COMPLETE;
out:
    result->error = error;
    return error;
}
enum hg1_nor_error hg1_nor_program_page(struct hg1_nor *nor,
    uint32_t offset, const uint8_t *source, size_t size)
{
    return hg1_nor_program_page_report(nor, offset, source, size, 0);
}
enum hg1_nor_error hg1_nor_erase(struct hg1_nor *nor,
    uint32_t offset, size_t size)
{
    uint8_t readback[HG1_NOR_PAGE];
    enum hg1_nor_error error = usable(nor);
    if (error) return error;
    if (!size || !in_flash(offset, size) || !in_window(nor, offset, size))
        return HG1_NOR_BOUNDS;
    if ((offset & (HG1_NOR_SECTOR - 1u)) ||
        (size & (HG1_NOR_SECTOR - 1u))) return HG1_NOR_ALIGNMENT;
    while (size) {
        uint32_t at;
        error = write_enable(nor, offset, HG1_NOR_SECTOR);
        if (error) return error;
        error = exchange(nor, 0x20, 3, offset, 0, 0, 0);
        if (error) return error;
        error = finish_write(nor);
        if (error) return error;
        for (at = 0; at < HG1_NOR_SECTOR; at += HG1_NOR_PAGE) {
            size_t i;
            error = hg1_nor_read(nor, offset + at, readback, sizeof(readback));
            if (error) return error;
            for (i = 0; i < sizeof(readback); ++i)
                if (readback[i] != 0xffu) {nor->ready = 0; return HG1_NOR_READBACK;}
        }
        offset += HG1_NOR_SECTOR; size -= HG1_NOR_SECTOR;
    }
    return HG1_NOR_OK;
}
