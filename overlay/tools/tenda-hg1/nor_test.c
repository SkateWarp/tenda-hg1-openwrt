/* SPDX-License-Identifier: GPL-2.0-only
 * Native/Malta protocol tests: synthetic flash and a strict transaction model.
 * No MMIO, stock routines, device captures, or hardware access.
 */
#include "nor_fixture.h"
#include <limits.h>
#include <string.h>

#define REQUIRE(c) do { if (!(c)) return __LINE__; } while (0)
#define BASE HG1_NOR_BOOT_END
#define LIMIT (BASE + 0x3000u)
#define POLLS 4u
#define CALLS 512u
#if defined(ZRV_PLATFORM_MALTA)
#define FLASH ((uint8_t *)(uintptr_t)0xa0800000u)
#else
static uint8_t flash[HG1_NOR_SIZE];
#define FLASH flash
#endif

struct transaction {
    uint32_t address;
    size_t size;
    uint8_t command, address_bytes, dummy_bytes;
};
struct fake_bus {
    struct transaction calls[CALLS];
    uint8_t id[3], sfdp[256], sr1, sr2;
    unsigned count, bad, mutations, programs, erases, wrens;
    unsigned busy_reads, busy_after_write, stuck_busy;
    unsigned ignore_wren, busy_on_wren, keep_wel;
    unsigned fail_call, fail_after, corrupt_program, corrupt_erase;
    unsigned relative_failure, extended_trace;
    uint8_t *storage;
    uint8_t *change_source;
};
static struct fake_bus fake;
void independent_test_nor_context(const void **pointer, size_t *size)
{ *pointer = &fake; *size = sizeof(fake); }
static struct hg1_nor nor;
static uint8_t input[257], output[513];

static void le32(uint8_t *out, uint32_t word)
{
    out[0] = (uint8_t)word; out[1] = (uint8_t)(word >> 8);
    out[2] = (uint8_t)(word >> 16); out[3] = (uint8_t)(word >> 24);
}
static void parameter(uint8_t *out, uint8_t id, uint8_t words, unsigned pointer)
{
    out[0] = id; out[1] = 0; out[2] = 1; out[3] = words;
    out[4] = (uint8_t)pointer; out[5] = (uint8_t)(pointer >> 8);
    out[6] = (uint8_t)(pointer >> 16); out[7] = 0xff;
}
static void sfdp_fixture(void)
{
    /* Manufacturer AS Rev.2.2 pp49-52. This is a synthetic published profile,
     * never evidence that a physical part has been independently qualified. */
    memset(fake.sfdp, 0xff, sizeof(fake.sfdp));
    memcpy(fake.sfdp, "SFDP", 4);
    fake.sfdp[4] = 0; fake.sfdp[5] = 1; fake.sfdp[6] = 1;
    parameter(fake.sfdp + 8, 0, 9, 0x30);
    parameter(fake.sfdp + 16, 0x68, 3, 0x60);
    le32(fake.sfdp + 0x30, 0xfff120e5u);
    le32(fake.sfdp + 0x34, 0x03ffffffu);
    le32(fake.sfdp + 0x38, 0x6b08eb44u);
    le32(fake.sfdp + 0x3c, 0xbb423b08u);
    le32(fake.sfdp + 0x40, 0xffffffeeu);
    le32(fake.sfdp + 0x44, 0xff00ffffu);
    le32(fake.sfdp + 0x48, 0xeb44ffffu);
    le32(fake.sfdp + 0x4c, 0x520f200cu);
    le32(fake.sfdp + 0x50, 0xff00d810u);
    le32(fake.sfdp + 0x60, 0x27003600u);
    le32(fake.sfdp + 0x64, 0x6477f99eu);
    le32(fake.sfdp + 0x68, 0xffffebfcu);
}
static void reset_fixture(void)
{
    memset(&fake, 0, sizeof(fake));
    memset(&nor, 0, sizeof(nor));
    fake.storage = FLASH;
    fake.id[0] = 0x68; fake.id[1] = 0x40; fake.id[2] = 0x17;
    sfdp_fixture();
    memset(FLASH + BASE, 0xff, LIMIT - BASE);
    memset(FLASH + HG1_NOR_SIZE - HG1_NOR_SECTOR,
           0xff, HG1_NOR_SECTOR);
    memset(input, 0x5a, sizeof(input));
    memset(output, 0xa5, sizeof(output));
}
static void clear_trace(void)
{
    fake.count = fake.bad = fake.mutations = fake.programs = fake.erases = fake.wrens = 0;
}
static int transfer(void *context, uint8_t command, unsigned address_bytes,
                    unsigned dummy_bytes, uint32_t address,
                    const uint8_t *transmit, uint8_t *receive, size_t size)
{
    struct fake_bus *bus = context;
    struct transaction *call;
    unsigned addressed = command == 0x03 || command == 0x02 ||
                         command == 0x20 || command == 0x5a;
    size_t i;
    if (bus != &fake || !bus->storage || bus->count == UINT_MAX ||
        (!bus->extended_trace && bus->count >= CALLS)) {fake.bad = 1; return -1;}
    if (bus->count < CALLS) {
        call = &bus->calls[bus->count];
        call->command = command; call->address = address; call->size = size;
        call->address_bytes = (uint8_t)address_bytes;
        call->dummy_bytes = (uint8_t)dummy_bytes;
    }
    ++bus->count;
    if (address_bytes != (addressed ? 3u : 0u) ||
        dummy_bytes != (command == 0x5a ? 1u : 0u) ||
        (!addressed && address) || (transmit && receive)) goto invalid;
    if (bus->fail_call == bus->count && !bus->fail_after) return -1;
    if (bus->relative_failure && !--bus->relative_failure) return -1;
    switch (command) {
    case 0x05:
        if (!receive || transmit || size != 1) goto invalid;
        *receive = bus->sr1;
        if (bus->stuck_busy || bus->busy_reads) *receive |= 1;
        if (bus->busy_reads) --bus->busy_reads;
        break;
    case 0x35:
        if (!receive || transmit || size != 1) goto invalid;
        *receive = bus->sr2;
        break;
    case 0x9f:
        if (!receive || transmit || size != sizeof(bus->id)) goto invalid;
        memcpy(receive, bus->id, size);
        break;
    case 0x5a:
        if (!receive || transmit || !size || size > 256 ||
            address > 0xffffffu || size > 0x1000000u - address) goto invalid;
        for (i = 0; i < size; ++i)
            receive[i] = address + i < sizeof(bus->sfdp) ? bus->sfdp[address + i] : 0xff;
        break;
    case 0x03:
        if (!receive || transmit || !size || size > HG1_NOR_PAGE ||
            address >= HG1_NOR_SIZE || size > HG1_NOR_SIZE - address ||
            bus->stuck_busy || bus->busy_reads || (bus->sr1 & 1u)) goto invalid;
        memcpy(receive, bus->storage + address, size);
        if (bus->change_source) {*bus->change_source = 0; bus->change_source = 0;}
        break;
    case 0x06:
        if (transmit || receive || size || bus->stuck_busy || bus->busy_reads) goto invalid;
        ++bus->wrens;
        if (!bus->ignore_wren) bus->sr1 |= 2u;
        if (bus->busy_on_wren) bus->sr1 |= 1u;
        break;
    case 0x02:
        if (!transmit || receive || !size || size > HG1_NOR_PAGE ||
            address < BASE || address >= HG1_NOR_SIZE ||
            size > HG1_NOR_SIZE - address ||
            size > HG1_NOR_PAGE - (address & (HG1_NOR_PAGE - 1u)) ||
            (bus->sr1 & 3u) != 2u || bus->busy_reads || bus->stuck_busy) goto invalid;
        ++bus->programs; ++bus->mutations;
        for (i = 0; i < size; ++i) bus->storage[address + i] &= transmit[i];
        if (bus->corrupt_program) bus->storage[address] ^= 1u;
        bus->busy_reads = bus->busy_after_write;
        if (!bus->keep_wel) bus->sr1 &= (uint8_t)~2u;
        break;
    case 0x20:
        if (transmit || receive || size || address < BASE ||
            address > HG1_NOR_SIZE - HG1_NOR_SECTOR ||
            (address & (HG1_NOR_SECTOR - 1u)) ||
            (bus->sr1 & 3u) != 2u || bus->busy_reads || bus->stuck_busy) goto invalid;
        ++bus->erases; ++bus->mutations;
        memset(bus->storage + address, 0xff, HG1_NOR_SECTOR);
        if (bus->corrupt_erase) bus->storage[address + HG1_NOR_SECTOR - 1] = 0;
        bus->busy_reads = bus->busy_after_write;
        if (!bus->keep_wel) bus->sr1 &= (uint8_t)~2u;
        break;
    default:
        /* In particular, changing QE/protection/OTP, reset, and resume commands
         * have no place in this driver and immediately fail the fake bus. */
        goto invalid;
    }
    return bus->fail_call == bus->count && bus->fail_after ? -1 : 0;
invalid:
    bus->bad = 1;
    return -1;
}
enum hg1_nor_error independent_test_nor_attach(
    struct hg1_nor *attached, uint8_t *storage, size_t size)
{
    struct hg1_nor_bus bus = {transfer, &fake};
    if (!attached || !storage || size != HG1_NOR_SIZE) {
        if (attached) attached->ready = 0;
        return HG1_NOR_ARGUMENT;
    }
    memset(&fake, 0, sizeof(fake));
    fake.storage = storage; fake.extended_trace = 1;
    fake.id[0] = 0x68; fake.id[1] = 0x40; fake.id[2] = 0x17;
    sfdp_fixture();
    return hg1_nor_probe(attached, &bus, HG1_NOR_BY25Q64AS,
                                 BASE, BASE + 0x4000u, POLLS);
}
void independent_test_nor_fail_after(unsigned commands)
{
    fake.fail_call = fake.fail_after = 0;
    fake.relative_failure = commands;
}
static enum hg1_nor_error probe(enum hg1_nor_profile profile,
                                        uint32_t begin, uint32_t end)
{
    struct hg1_nor_bus bus = {transfer, &fake};
    return hg1_nor_probe(&nor, &bus, profile, begin, end, POLLS);
}
static unsigned command_count(uint8_t command)
{
    unsigned i, count = 0;
    for (i = 0; i < fake.count; ++i) count += fake.calls[i].command == command;
    return count;
}
static int inhibited(void)
{
    unsigned count = fake.count;
    REQUIRE(hg1_nor_read(&nor, BASE, output, 1) == HG1_NOR_UNINITIALIZED);
    REQUIRE(hg1_nor_program_page(&nor, BASE, input, 1) == HG1_NOR_UNINITIALIZED);
    REQUIRE(hg1_nor_erase(&nor, BASE, 4096) == HG1_NOR_UNINITIALIZED);
    REQUIRE(fake.count == count);
    return 0;
}
static int probe_tests(void)
{
    static const struct {unsigned offset; uint8_t value;} malformed[] = {
        {0, 'X'}, {4, 1}, {5, 0}, {6, 8}, {7, 0},
        {8, 1}, {9, 1}, {10, 0}, {11, 0}, {11, 2}, {11, 8},
        {12, 0x31}, {12, 8}, {15, 0}, {16, 0x69}, {17, 1},
        {18, 0}, {19, 0}, {19, 2}, {20, 0x61}, {23, 0},
        {0x30, 0xe4}, {0x31, 0x21}, {0x32, 0xf3},
        {0x34, 0xfe}, {0x37, 4}, {0x64, 0x9f}, {0x65, 0xe9}
    };
    unsigned i, successful_calls;
    struct hg1_nor_bus bus = {transfer, &fake}, missing = {0, &fake};
    reset_fixture();
    REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_OK);
    REQUIRE(nor.ready == 1 && !fake.bad && !fake.mutations && !fake.wrens);
    REQUIRE(command_count(0x9f) == 1 && command_count(0x5a) >= 5);
    successful_calls = fake.count;
    for (i = 1; i <= successful_calls; ++i) {
        reset_fixture(); fake.fail_call = i;
        REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_IO);
        REQUIRE(!nor.ready && !fake.wrens && !fake.mutations && !fake.bad);
        REQUIRE(!inhibited());
    }
    for (i = 0; i < sizeof(malformed) / sizeof(malformed[0]); ++i) {
        reset_fixture(); fake.sfdp[malformed[i].offset] = malformed[i].value;
        REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_ID);
        REQUIRE(!nor.ready && !fake.wrens && !fake.mutations && !fake.bad);
    }
    reset_fixture();
    le32(fake.sfdp + 0x64, 0x6477e99fu); /* Published ES value: same JEDEC ID. */
    REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_ID);
    REQUIRE(!nor.ready && !fake.wrens);
    REQUIRE(probe(HG1_NOR_BY25Q64_READ_ONLY, BASE, BASE) == HG1_NOR_OK);
    clear_trace();
    REQUIRE(hg1_nor_read(&nor, BASE, output, 1) == HG1_NOR_OK);
    REQUIRE(hg1_nor_program_page(&nor, BASE, input, 1) == HG1_NOR_BOUNDS);
    REQUIRE(hg1_nor_erase(&nor, BASE, 4096) == HG1_NOR_BOUNDS);
    REQUIRE(!fake.wrens && !fake.mutations && !command_count(0x5a));

    reset_fixture(); fake.sfdp[6] = 2;
    parameter(fake.sfdp + 24, 0, 9, 0x30);
    REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_ID);
    reset_fixture(); fake.sfdp[6] = 2;
    parameter(fake.sfdp + 24, 0x68, 3, 0x60);
    REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_ID);
    reset_fixture(); parameter(fake.sfdp + 8, 0, 9, 0xfffffcu);
    REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_ID);
    reset_fixture(); fake.sfdp[6] = 0; /* Missing vendor table. */
    REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_ID);
    reset_fixture();
    /* Headers may be reordered; parameter offsets must be followed. */
    memcpy(fake.sfdp + 0x80, fake.sfdp + 0x30, 36);
    memcpy(fake.sfdp + 0xc0, fake.sfdp + 0x60, 12);
    memset(fake.sfdp + 0x30, 0, 36); memset(fake.sfdp + 0x60, 0, 12);
    parameter(fake.sfdp + 8, 0x68, 3, 0xc0);
    parameter(fake.sfdp + 16, 0, 9, 0x80);
    REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_OK);
    REQUIRE(!fake.bad && !fake.wrens);
    for (i = 0; i < 3; ++i) {
        reset_fixture(); fake.id[i] ^= 1;
        REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_ID);
        REQUIRE(!nor.ready && !command_count(0x5a));
    }
    reset_fixture(); fake.stuck_busy = 1;
    REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_TIMEOUT);
    REQUIRE(fake.count == POLLS && !command_count(0x9f) && !nor.ready);
    for (i = 0; i < 2; ++i) {
        reset_fixture(); fake.sr2 = i ? 0x80 : 0x04;
        REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_SUSPENDED);
        REQUIRE(!nor.ready && !fake.wrens && !fake.mutations);
    }
    /* Failed reconfiguration must revoke a previously usable instance. */
    for (i = 0; i < 12; ++i) {
        enum hg1_nor_error error;
        reset_fixture();
        REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_OK);
        clear_trace();
        switch (i) {
        case 0: error = hg1_nor_probe(&nor, 0, 1, BASE, LIMIT, POLLS); break;
        case 1: error = hg1_nor_probe(&nor, &missing, 1, BASE, LIMIT, POLLS); break;
        case 2: error = hg1_nor_probe(&nor, &bus, 1, BASE, LIMIT, 0); break;
        case 3: error = hg1_nor_probe(&nor, &bus, 1, BASE, LIMIT, 1048577u); break;
        case 4: error = hg1_nor_probe(&nor, &bus, 99, BASE, LIMIT, POLLS); break;
        case 5: error = hg1_nor_probe(&nor, &bus, 1, BASE - 4096, LIMIT, POLLS); break;
        case 6: error = hg1_nor_probe(&nor, &bus, 1, BASE, HG1_NOR_SIZE + 4096, POLLS); break;
        case 7: error = hg1_nor_probe(&nor, &bus, 1, LIMIT, BASE, POLLS); break;
        case 8: error = hg1_nor_probe(&nor, &bus, 1, BASE + 1, LIMIT, POLLS); break;
        case 9: error = hg1_nor_probe(&nor, &bus, 1, BASE, LIMIT - 1, POLLS); break;
        case 10: error = hg1_nor_probe(&nor, &bus, 0, BASE, LIMIT, POLLS); break;
        default: error = hg1_nor_probe(&nor, &bus, 1, 0xfffff000u, 0xfffff000u, POLLS); break;
        }
        REQUIRE(error == HG1_NOR_ARGUMENT && !nor.ready && !fake.count);
        REQUIRE(!inhibited());
    }
    REQUIRE(hg1_nor_probe(0, &bus, 1, BASE, LIMIT, POLLS) == HG1_NOR_ARGUMENT);
    return 0;
}

static int read_tests(void)
{
    unsigned i, count;
    uintptr_t crossing;
    struct hg1_nor saved;
    reset_fixture();
    REQUIRE(probe(HG1_NOR_BY25Q64_READ_ONLY, BASE, BASE) == HG1_NOR_OK);
    clear_trace();
    for (i = 0; i < sizeof(output); ++i) FLASH[BASE + i] = (uint8_t)(i ^ 0x69u);
    REQUIRE(hg1_nor_read(&nor, BASE, output, sizeof(output)) == HG1_NOR_OK);
    REQUIRE(command_count(0x03) == 3 && !fake.bad);
    for (i = 0; i < sizeof(output); ++i) REQUIRE(output[i] == (uint8_t)(i ^ 0x69u));
    count = fake.count;
    REQUIRE(hg1_nor_read(&nor, HG1_NOR_SIZE, 0, 0) == HG1_NOR_OK);
    REQUIRE(hg1_nor_read(&nor, HG1_NOR_SIZE, output, 1) == HG1_NOR_BOUNDS);
    REQUIRE(hg1_nor_read(&nor, UINT32_MAX, output, 1) == HG1_NOR_BOUNDS);
    REQUIRE(hg1_nor_read(&nor, 0, output, SIZE_MAX) != HG1_NOR_OK);
    REQUIRE(hg1_nor_read(&nor, BASE, 0, 1) == HG1_NOR_ARGUMENT);
    REQUIRE(hg1_nor_read(&nor, BASE, (uint8_t *)&nor, 1) == HG1_NOR_ARGUMENT);
    REQUIRE(hg1_nor_read(&nor, BASE, (uint8_t *)(uintptr_t)(UINTPTR_MAX - 1), 4) == HG1_NOR_ARGUMENT);
    memcpy(&saved, &nor, sizeof(saved));
    for (crossing = 0x7ffffffcu; crossing <= 0xbffffffcu; crossing += 0x20000000u)
        REQUIRE(hg1_nor_read(&nor, BASE, (uint8_t *)crossing, 8) == HG1_NOR_ARGUMENT);
    REQUIRE(!memcmp(&saved, &nor, sizeof(saved)));
    REQUIRE(fake.count == count);
#if defined(ZRV_PLATFORM_MALTA)
    REQUIRE(hg1_nor_read(&nor, BASE,
        (uint8_t *)((uintptr_t)&nor ^ 0x20000000u), 1) == HG1_NOR_ARGUMENT);
#endif
    clear_trace(); fake.busy_reads = POLLS - 1;
    REQUIRE(hg1_nor_read(&nor, BASE, output, 1) == HG1_NOR_OK);
    REQUIRE(command_count(0x05) == POLLS && command_count(0x03) == 1);
    clear_trace(); fake.busy_reads = POLLS;
    REQUIRE(hg1_nor_read(&nor, BASE, output, 1) == HG1_NOR_TIMEOUT);
    REQUIRE(command_count(0x05) == POLLS && !command_count(0x03) && !nor.ready);
    REQUIRE(!inhibited());
    for (i = 0; i < 2; ++i) {
        reset_fixture();
        REQUIRE(probe(HG1_NOR_BY25Q64_READ_ONLY, BASE, BASE) == HG1_NOR_OK);
        clear_trace(); fake.sr2 = i ? 0x80 : 0x04;
        REQUIRE(hg1_nor_read(&nor, BASE, output, 1) == HG1_NOR_SUSPENDED);
        REQUIRE(!command_count(0x03) && !fake.wrens && !fake.mutations);
    }
    return 0;
}

static int program_tests(void)
{
    unsigned i, count, program_at = CALLS, read_at = CALLS;
    uintptr_t crossing;
    struct hg1_nor saved;
    reset_fixture();
    REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_OK);
    clear_trace(); fake.busy_after_write = 2; fake.sr1 = 0x80; fake.sr2 = 0x3b;
    REQUIRE(hg1_nor_program_page(&nor, BASE, input, 256) == HG1_NOR_OK);
    REQUIRE(fake.programs == 1 && fake.wrens == 1 && !fake.bad);
    REQUIRE(fake.sr1 == 0x80 && fake.sr2 == 0x3b);
    REQUIRE(!memcmp(FLASH + BASE, input, 256));
    for (i = 0; i < fake.count; ++i) {
        if (fake.calls[i].command == 0x02) program_at = i;
        if (fake.calls[i].command == 0x03 && i > program_at) read_at = i;
    }
    REQUIRE(program_at >= 2 && program_at < fake.count && read_at < fake.count);
    REQUIRE(fake.calls[program_at - 2].command == 0x06);
    REQUIRE(fake.calls[program_at - 1].command == 0x05);
    REQUIRE(fake.calls[program_at].address == BASE && fake.calls[program_at].size == 256);
    REQUIRE(fake.calls[program_at + 1].command == 0x05 &&
            fake.calls[program_at + 2].command == 0x05 &&
            fake.calls[program_at + 3].command == 0x05);
    REQUIRE(fake.calls[read_at].address == BASE && fake.calls[read_at].size == 256);
    clear_trace();
    REQUIRE(hg1_nor_program_page(&nor, BASE, input, 256) == HG1_NOR_OK);
    REQUIRE(!fake.wrens && !fake.programs); /* Already-equal data is a read-only no-op. */
    clear_trace(); input[0] = 0xff;
    REQUIRE(hg1_nor_program_page(&nor, BASE, input, 1) == HG1_NOR_NEEDS_ERASE);
    REQUIRE(!fake.wrens && !fake.mutations && FLASH[BASE] == 0x5a);
    input[0] = 0x5a; input[255] = 0xff;
    REQUIRE(hg1_nor_program_page(&nor, BASE, input, 256) == HG1_NOR_NEEDS_ERASE);
    REQUIRE(!fake.wrens && !fake.mutations && FLASH[BASE + 255] == 0x5a);
    input[255] = 0x5a;
    count = fake.count;
    REQUIRE(hg1_nor_program_page(&nor, BASE - 1, input, 1) == HG1_NOR_BOUNDS);
    REQUIRE(hg1_nor_program_page(&nor, LIMIT, input, 1) == HG1_NOR_BOUNDS);
    REQUIRE(hg1_nor_program_page(&nor, BASE, input, 257) == HG1_NOR_ALIGNMENT);
    REQUIRE(hg1_nor_program_page(&nor, BASE + 255, input, 2) == HG1_NOR_ALIGNMENT);
    REQUIRE(hg1_nor_program_page(&nor, BASE, input, 0) == HG1_NOR_ARGUMENT);
    REQUIRE(hg1_nor_program_page(&nor, BASE, 0, 1) == HG1_NOR_ARGUMENT);
    REQUIRE(hg1_nor_program_page(&nor, BASE, (const uint8_t *)&nor, 1) == HG1_NOR_ARGUMENT);
    REQUIRE(hg1_nor_program_page(&nor, UINT32_MAX, input, 1) == HG1_NOR_BOUNDS);
    memcpy(&saved, &nor, sizeof(saved));
    for (crossing = 0x7ffffffcu; crossing <= 0xbffffffcu; crossing += 0x20000000u)
        REQUIRE(hg1_nor_program_page(&nor, BASE, (const uint8_t *)crossing, 8) ==
                HG1_NOR_ARGUMENT);
    REQUIRE(!memcmp(&saved, &nor, sizeof(saved)));
    REQUIRE(fake.count == count);
    reset_fixture();
    REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_OK);
    clear_trace(); fake.change_source = input;
    REQUIRE(hg1_nor_program_page(&nor, BASE + 255, input, 1) == HG1_NOR_OK);
    REQUIRE(input[0] == 0 && FLASH[BASE + 255] == 0x5a && fake.programs == 1);
    reset_fixture();
    REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_OK);
    clear_trace(); fake.corrupt_program = 1;
    REQUIRE(hg1_nor_program_page(&nor, BASE, input, 1) == HG1_NOR_READBACK);
    REQUIRE(fake.programs == 1 && !nor.ready && !fake.bad);
    REQUIRE(!inhibited());
    for (i = 0; i < 3; ++i) {
        reset_fixture();
        REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_OK);
        clear_trace();
        fake.ignore_wren = i == 0; fake.busy_on_wren = i == 1; fake.keep_wel = i == 2;
        REQUIRE(hg1_nor_program_page(&nor, BASE, input, 1) == HG1_NOR_WRITE_ENABLE);
        REQUIRE(fake.programs == (i == 2) && !nor.ready && !fake.bad);
        REQUIRE(!inhibited());
    }
    reset_fixture();
    REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_OK);
    clear_trace(); fake.busy_after_write = POLLS;
    REQUIRE(hg1_nor_program_page(&nor, BASE, input, 1) == HG1_NOR_TIMEOUT);
    REQUIRE(fake.programs == 1 && !nor.ready && !fake.bad);
    REQUIRE(!inhibited());
    return 0;
}

static int erase_tests(void)
{
    unsigned i, previous_reads = 0, erases = 0, count;
    reset_fixture();
    REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_OK);
    clear_trace(); memset(FLASH + BASE, 0, 8192);
    FLASH[BASE - 1] = 0x12; FLASH[BASE + 8192] = 0x34;
    fake.busy_after_write = 1;
    REQUIRE(hg1_nor_erase(&nor, BASE, 8192) == HG1_NOR_OK);
    REQUIRE(fake.erases == 2 && fake.wrens == 2 && !fake.programs && !fake.bad);
    REQUIRE(FLASH[BASE - 1] == 0x12 && FLASH[BASE + 8192] == 0x34);
    for (i = 0; i < 8192; ++i) REQUIRE(FLASH[BASE + i] == 0xff);
    for (i = 0; i < fake.count; ++i) {
        if (fake.calls[i].command == 0x03) ++previous_reads;
        if (fake.calls[i].command == 0x20) {
            REQUIRE(previous_reads == erases * 16u);
            REQUIRE(i >= 2 && fake.calls[i - 2].command == 0x06 && fake.calls[i - 1].command == 0x05);
            REQUIRE(fake.calls[i].address == BASE + erases * 4096u);
            ++erases;
        }
    }
    REQUIRE(previous_reads == 32 && erases == 2);
    count = fake.count;
    REQUIRE(hg1_nor_erase(&nor, BASE - 4096, 4096) == HG1_NOR_BOUNDS);
    REQUIRE(hg1_nor_erase(&nor, LIMIT - 4096, 8192) == HG1_NOR_BOUNDS);
    REQUIRE(hg1_nor_erase(&nor, BASE + 1, 4096) == HG1_NOR_ALIGNMENT);
    REQUIRE(hg1_nor_erase(&nor, BASE, 4095) == HG1_NOR_ALIGNMENT);
    REQUIRE(hg1_nor_erase(&nor, BASE, 0) == HG1_NOR_BOUNDS);
    REQUIRE(hg1_nor_erase(&nor, UINT32_MAX, 4096) == HG1_NOR_BOUNDS);
    REQUIRE(hg1_nor_erase(&nor, BASE, SIZE_MAX) == HG1_NOR_BOUNDS);
    REQUIRE(fake.count == count);
    reset_fixture();
    REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_OK);
    clear_trace(); fake.corrupt_erase = 1;
    REQUIRE(hg1_nor_erase(&nor, BASE, 8192) == HG1_NOR_READBACK);
    REQUIRE(fake.erases == 1 && !nor.ready && !fake.bad);
    REQUIRE(FLASH[BASE + 4095] == 0);
    REQUIRE(!inhibited());
    reset_fixture();
    REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_OK);
    clear_trace(); fake.busy_after_write = POLLS;
    REQUIRE(hg1_nor_erase(&nor, BASE, 8192) == HG1_NOR_TIMEOUT);
    REQUIRE(fake.erases == 1 && !nor.ready && !fake.bad);
    REQUIRE(!inhibited());
    return 0;
}

/* Independent lookup of all published sizes; no shift/capping implementation
 * shared with the driver under test. Test endpoints around both large and small
 * protected regions, including the 256 KiB boot/window boundary. */
static int protection_tests(void)
{
    static const uint32_t sizes[2][8] = {
        {0, 0x20000, 0x40000, 0x80000, 0x100000, 0x200000, 0x400000, 0x800000},
        {0, 0x1000, 0x2000, 0x4000, 0x8000, 0x8000, 0x8000, 0x800000}
    };
    static const uint32_t offsets[] = {
        BASE, 0x7ffff, 0x80000, 0x3fffff, 0x400000,
        0x7f7fff, 0x7f8000, 0x7fbfff, 0x7fc000,
        0x7fdfff, 0x7fe000, 0x7fefff, 0x7ff000, 0x7fffff
    };
    unsigned bits, cmp, i;
    for (bits = 0; bits < 32; ++bits) {
        uint32_t size = sizes[(bits >> 4) & 1u][bits & 7u];
        for (cmp = 0; cmp < 2; ++cmp) for (i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i) {
            uint32_t offset = offsets[i];
            unsigned protected = bits & 8u ? offset < size : offset >= HG1_NOR_SIZE - size;
            enum hg1_nor_error error;
            protected ^= cmp;
            reset_fixture();
            REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, HG1_NOR_SIZE) == HG1_NOR_OK);
            clear_trace(); fake.sr1 = (uint8_t)(bits << 2); fake.sr2 = (uint8_t)(cmp << 6);
            FLASH[offset] = 0xff; input[0] = 0;
            error = hg1_nor_program_page(&nor, offset, input, 1);
            REQUIRE(error == (protected ? HG1_NOR_PROTECTED : HG1_NOR_OK));
            REQUIRE(!fake.bad && fake.programs == !protected && fake.wrens == !protected);
            REQUIRE(FLASH[offset] == (protected ? 0xff : 0));
        }
    }
    for (i = 0; i < 2; ++i) {
        reset_fixture();
        REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_OK);
        clear_trace(); fake.sr2 = i ? 0x80 : 0x04;
        REQUIRE(hg1_nor_program_page(&nor, BASE, input, 1) == HG1_NOR_SUSPENDED);
        REQUIRE(!fake.wrens && !fake.mutations);
        /* Reprobe independently; a suspended rejection may revoke readiness. */
        reset_fixture();
        REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_OK);
        clear_trace(); fake.sr2 = i ? 0x80 : 0x04;
        REQUIRE(hg1_nor_erase(&nor, BASE, 4096) == HG1_NOR_SUSPENDED);
        REQUIRE(!fake.wrens && !fake.mutations);
    }
    /* A range beginning outside protection but extending into it must fail. */
    reset_fixture();
    REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, HG1_NOR_SIZE) == HG1_NOR_OK);
    clear_trace(); fake.sr1 = 4; /* Upper 128 KiB. */
    memset(FLASH + 0x7df000, 0, 8192);
    REQUIRE(hg1_nor_erase(&nor, 0x7df000, 8192) == HG1_NOR_PROTECTED);
    REQUIRE(fake.erases == 1 && FLASH[0x7e0000] != 0xff);
    return 0;
}

static int injected_failures(void)
{
    unsigned operation, total, failure, after, i;
    for (operation = 0; operation < 2; ++operation) {
        reset_fixture();
        REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_OK);
        clear_trace();
        if (operation) {
            memset(FLASH + BASE, 0, 8192);
            REQUIRE(hg1_nor_erase(&nor, BASE, 8192) == HG1_NOR_OK);
        } else REQUIRE(hg1_nor_program_page(&nor, BASE, input, 16) == HG1_NOR_OK);
        total = fake.count;
        for (failure = 1; failure <= total; ++failure) for (after = 0; after < 2; ++after) {
            enum hg1_nor_error error;
            reset_fixture();
            REQUIRE(probe(HG1_NOR_BY25Q64AS, BASE, LIMIT) == HG1_NOR_OK);
            clear_trace();
            if (operation) memset(FLASH + BASE, 0, 8192);
            FLASH[BASE - 1] = 0x12; FLASH[BASE + 8192] = 0x34;
            fake.fail_call = failure; fake.fail_after = after;
            error = operation ? hg1_nor_erase(&nor, BASE, 8192) :
                                hg1_nor_program_page(&nor, BASE, input, 16);
            REQUIRE(error == HG1_NOR_IO && !nor.ready && !fake.bad);
            REQUIRE(fake.count == failure);
            REQUIRE(FLASH[BASE - 1] == 0x12 && FLASH[BASE + 8192] == 0x34);
            if (operation) {
                for (i = 0; i < 8192; ++i)
                    REQUIRE(FLASH[BASE + i] == (i / 4096u < fake.erases ? 0xff : 0));
            } else REQUIRE(FLASH[BASE] == (fake.programs ? 0x5a : 0xff));
            REQUIRE(!inhibited());
        }
    }
    return 0;
}
static int attachment_tests(void)
{
    struct hg1_nor attached;
    uint32_t i;
    unsigned before;
    memset(FLASH, 0x97, HG1_NOR_SIZE);
    REQUIRE(independent_test_nor_attach(&attached, FLASH, HG1_NOR_SIZE) == HG1_NOR_OK);
    REQUIRE(attached.write_begin == BASE && attached.write_end == BASE + 0x4000u);
    for (i = 0; i < HG1_NOR_SIZE; ++i) REQUIRE(FLASH[i] == 0x97);
    /* Persistence of both environments exceeds the diagnostic trace capacity;
     * an attached bus must keep executing while retaining only its prefix. */
    for (i = 0; i < CALLS; ++i)
        REQUIRE(hg1_nor_read(&attached, BASE, output, 1) == HG1_NOR_OK);
    REQUIRE(fake.count > CALLS && !fake.bad && output[0] == 0x97);
    input[0] = 0;
    REQUIRE(hg1_nor_program_page(&attached, BASE + 0x3fffu, input, 1) == HG1_NOR_OK);
    REQUIRE(FLASH[BASE + 0x3fffu] == 0 && FLASH[BASE + 0x4000u] == 0x97);
    REQUIRE(hg1_nor_program_page(&attached, BASE + 0x4000u, input, 1) == HG1_NOR_BOUNDS);
    independent_test_nor_fail_after(1);
    independent_test_nor_fail_after(0);
    REQUIRE(hg1_nor_read(&attached, BASE, output, 1) == HG1_NOR_OK);
    before = fake.count;
    independent_test_nor_fail_after(3);
    REQUIRE(hg1_nor_read(&attached, BASE, output, 1) == HG1_NOR_IO);
    REQUIRE(fake.count == before + 3 && !attached.ready);
    REQUIRE(independent_test_nor_attach(&attached, FLASH, HG1_NOR_SIZE) == HG1_NOR_OK);
    REQUIRE(FLASH[BASE + 0x3fffu] == 0);
    before = fake.count;
    independent_test_nor_fail_after(1);
    REQUIRE(hg1_nor_program_page(&attached, BASE, input, 1) == HG1_NOR_IO);
    REQUIRE(fake.count == before + 1 && !attached.ready && FLASH[BASE] == 0x97);
    REQUIRE(independent_test_nor_attach(&attached, FLASH, HG1_NOR_SIZE) == HG1_NOR_OK);
    REQUIRE(independent_test_nor_attach(&attached, FLASH, HG1_NOR_SIZE - 1) == HG1_NOR_ARGUMENT);
    REQUIRE(!attached.ready);
    REQUIRE(independent_test_nor_attach(&attached, 0, HG1_NOR_SIZE) == HG1_NOR_ARGUMENT);
    REQUIRE(independent_test_nor_attach(0, FLASH, HG1_NOR_SIZE) == HG1_NOR_ARGUMENT);
    return 0;
}
static int sfdp_selection_tests(void)
{
    unsigned variant;
    for (variant=0; variant<2; variant++) {
        reset_fixture();
        le32(fake.sfdp+0x64, variant ? 0x6477e99fu : 0x6477f99eu);
        REQUIRE(probe(HG1_NOR_BY25Q64_SFDP, BASE, HG1_NOR_SIZE)==HG1_NOR_OK);
        REQUIRE(nor.profile==(variant?HG1_NOR_BY25Q64ES:HG1_NOR_BY25Q64AS));
        REQUIRE(hg1_nor_program_page(&nor,BASE,input,256)==HG1_NOR_OK);
        REQUIRE(hg1_nor_erase(&nor,BASE,4096)==HG1_NOR_OK);
        for(unsigned off=0;off<BASE;off+=4096) {
            unsigned count=fake.count;
            REQUIRE(hg1_nor_program_page(&nor,off,input,1)==HG1_NOR_BOUNDS);
            REQUIRE(hg1_nor_erase(&nor,off,4096)==HG1_NOR_BOUNDS);
            REQUIRE(fake.count==count);
        }
    }
    reset_fixture(); le32(fake.sfdp+0x64,0);
    REQUIRE(probe(HG1_NOR_BY25Q64_SFDP,BASE,LIMIT)==HG1_NOR_ID);
    return 0;
}

int hg1_nor_selftest(void)
{
    int error;
    memset(FLASH, 0xff, HG1_NOR_SIZE);
    error = sfdp_selection_tests(); if (error) return error;
    error = probe_tests(); if (error) return error;
    error = read_tests(); if (error) return error;
    error = program_tests(); if (error) return error;
    error = erase_tests(); if (error) return error;
    error = protection_tests(); if (error) return error;
    error = injected_failures(); if (error) return error;
    return attachment_tests();
}

#include <stdio.h>
int main(void) {
    int error=hg1_nor_selftest();
    if (error) {
        char line[16]; unsigned n=sizeof(line)-1;
        line[n]=0;
        do { line[--n]='0'+error%10; error/=10; } while(error && n);
        puts("NOR assertion failed at source line:"); puts(line+n); return 1;
    }
    puts("PASS: HG1 NOR AS/ES SFDP, protected windows, WEL, program/erase readback, injected I/O and interrupted operations; simulated chip");
    return 0;
}
