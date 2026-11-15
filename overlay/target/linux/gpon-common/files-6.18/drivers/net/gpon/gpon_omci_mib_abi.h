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

#endif
