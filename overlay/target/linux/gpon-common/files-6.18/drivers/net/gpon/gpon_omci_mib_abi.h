/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef GPON_OMCI_MIB_ABI_H
#define GPON_OMCI_MIB_ABI_H

#define GPON_MIB_ABI_VERSION 1
#define GPON_MIB_MAX_RULES 128
#define GPON_MIB_MAX_DATA 16384
#ifndef GPON_MIB_DEVICE
#define GPON_MIB_DEVICE "/dev/omci-mib"
#endif

/* Class and instance are 16-bit ME identifiers. Attribute zero addresses
 * the instance. A profile lists rules in class, instance, attribute order.
 * The structures use the native Linux ABI and contain no pointers.
 */
enum gpon_mib_action {
	GPON_MIB_PRESENT = 1,
	GPON_MIB_HIDE,
	GPON_MIB_VALUE,
	GPON_MIB_TABLE,
};

struct gpon_mib_rule {
	unsigned short class_id;
	unsigned short instance;
	unsigned short offset;
	unsigned short length;
	unsigned char attribute;
	unsigned char action;
	unsigned short reserved;
};

struct gpon_mib_profile {
	unsigned short version;
	unsigned short count;
	unsigned int data_size;
	struct gpon_mib_rule rules[GPON_MIB_MAX_RULES];
	unsigned char data[];
};

enum gpon_mib_source {
	GPON_MIB_NATIVE = 1,
	GPON_MIB_OVERRIDE,
	GPON_MIB_MASKED,
};

/* One attribute read. offset addresses bytes of a table. The returned total
 * length is independent of how many bytes fit in this read.
 */
struct gpon_mib_query {
	unsigned short class_id;
	unsigned short instance;
	unsigned char attribute;
	unsigned char source;
	unsigned char table;
	unsigned char result;
	unsigned int offset;
	unsigned int length;
	unsigned char value[256];
};

#define GPON_MIB_QUERY _IOWR('o', 0x42, struct gpon_mib_query)
#define GPON_MIB_CHECK _IOW('o', 0x43, struct gpon_mib_rule)

/* Metadata enumerates upload-row instances, stored instances, local PRESENT
 * rules and concrete managed Huawei instances, plus ONU data (2, 0).
 * Vendor wildcard addressing is a compatibility policy, not an inventory;
 * QUERY may serve additional keys that this bounded list does not discover.
 * Attribute zero is an instance header. Header and attribute flags differ.
 * Table width is the native row width; the snapshot reports its byte length.
 * BODY returns up to 32 retained bytes; the wire GET body carries up to 25.
 * Existing profile actions and QUERY/CHECK layouts are unchanged.
 */
enum gpon_mib_instance_flags {
	GPON_MIB_INST_STATIC = 1,
	GPON_MIB_INST_DYNAMIC = 2,
	GPON_MIB_INST_LOCAL = 4,
	GPON_MIB_INST_HUAWEI = 8,
	GPON_MIB_INST_OPAQUE = 16,
	GPON_MIB_INST_VENDOR_POLICY = 32,
	GPON_MIB_INST_MASKED = 64,
};

enum gpon_mib_attribute_flags {
	GPON_MIB_ATTR_TABLE = 1,
	GPON_MIB_ATTR_RULE = 2,
	GPON_MIB_ATTR_STORED = 4,
	GPON_MIB_ATTR_COUNTED = 8,
	GPON_MIB_ATTR_MASKED = 16,
	GPON_MIB_ATTR_HIDDEN_UPLOAD = 32,
	/* The layout is known, but the native value backend is unavailable. */
	GPON_MIB_ATTR_UNAVAILABLE = 64,
};

struct gpon_mib_dump_entry {
	unsigned short class_id;
	unsigned short instance;
	unsigned char attribute;
	unsigned char flags;
	unsigned char width;
	unsigned char reserved;
	unsigned short known;
	unsigned short body_len;
};

#define GPON_MIB_DUMP_BATCH 64
enum gpon_mib_dump_status {
	GPON_MIB_DUMP_MORE,
	GPON_MIB_DUMP_END,
};

/* epoch zero establishes a dump on this open file. Later calls must use the
 * returned epoch and class filter. Owner replacement or structural mutation
 * invalidates the session. value_gen excludes optical samples and reads.
 * The explicit 24-byte header has no compiler padding before the entries.
 */
struct gpon_mib_dump {
	unsigned int epoch;
	unsigned int value_gen;
	unsigned short after_class;
	unsigned short after_instance;
	unsigned short class_filter;
	unsigned char after_attribute;
	unsigned char count;
	unsigned char status;
	unsigned char reserved;
	unsigned short rows_dropped;
	unsigned short reserved2;
	unsigned short reserved3;
	struct gpon_mib_dump_entry entries[GPON_MIB_DUMP_BATCH];
};

enum gpon_mib_snapshot_op {
	GPON_MIB_SNAPSHOT_TAKE = 1,
	GPON_MIB_SNAPSHOT_READ,
	GPON_MIB_SNAPSHOT_BODY,
};

/* TAKE freezes a table and returns a nonzero snapshot_id. READ must echo the
 * ID, dump epoch and attribute key. Replacement cannot mix previous pages.
 * BODY returns an opaque native body inline, with snapshot_id zero, and leaves
 * any table snapshot intact. Captures, READ and legacy QUERY on a bound fd
 * require the current controller and dump epoch; unbound QUERY is unchanged.
 * QUERY and snapshot operations on a bound fd also obey its class filter.
 * Captures require offset, length and snapshot_id zero. Once a TAKE passes
 * argument and session-key validation, it invalidates the preceding snapshot
 * before allocation/capture, including when that capture subsequently fails.
 * No model pointers survive a capture.
 */
struct gpon_mib_snapshot {
	unsigned short class_id;
	unsigned short instance;
	unsigned char attribute;
	unsigned char op;
	unsigned char reserved[2];
	unsigned int epoch;
	unsigned int snapshot_id;
	unsigned int offset;
	unsigned int length;
	unsigned int total_len;
	unsigned int value_len;
	unsigned char value[4096];
};

#define GPON_MIB_DUMP _IOWR('o', 0x44, struct gpon_mib_dump)
/* GPON_MIB_TABLE is the existing profile action, and must remain value four. */
#define GPON_MIB_SNAPSHOT _IOWR('o', 0x45, struct gpon_mib_snapshot)

#endif
