// SPDX-License-Identifier: GPL-2.0-or-later
/* Read-only inventory and values. One fd binds all reads to one controller. */
_Static_assert(sizeof(struct gpon_mib_dump) == 792, "OMCI dump ABI size");
_Static_assert(sizeof(struct gpon_mib_snapshot) == 4128, "OMCI snapshot ABI size");

struct mib_dump_reader {
	struct gpon_mib_dump page;
	struct gpon_mib_snapshot snapshot;
	unsigned char table[GPON_MIB_MAX_DATA];
	unsigned int epoch, first_gen, last_gen, dropped;
	unsigned short current_class, current_instance;
	unsigned long instances, attributes, values, unavailable, counted, masked;
	unsigned long long last_key;
	bool instance_masked;
};

static int dump_protocol_error(void)
{
	errno = EPROTO;
	return -1;
}

static unsigned long long dump_key(const struct gpon_mib_dump_entry *entry)
{
	return (unsigned long long)entry->class_id << 24 |
	       (unsigned int)entry->instance << 8 | entry->attribute;
}

static void dump_sources(unsigned int flags)
{
	static const struct { unsigned int flag; const char *name; } names[] = {
		{GPON_MIB_INST_STATIC, "native"},
		{GPON_MIB_INST_DYNAMIC, "stored"},
		{GPON_MIB_INST_LOCAL, "profile"},
		{GPON_MIB_INST_HUAWEI, "huawei"},
		{GPON_MIB_INST_OPAQUE, "opaque"},
		{GPON_MIB_INST_VENDOR_POLICY, "vendor-policy"},
	};
	bool separator = false;
	unsigned int i;

	for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		if (!(flags & names[i].flag))
			continue;
		printf("%s%s", separator ? "+" : "", names[i].name);
		separator = true;
	}
}

static bool dump_snapshot_key(const struct mib_dump_reader *reader,
			      const struct gpon_mib_dump_entry *entry, unsigned int op)
{
	const struct gpon_mib_snapshot *s = &reader->snapshot;

	return s->class_id == entry->class_id && s->instance == entry->instance &&
	       s->attribute == entry->attribute && s->op == op &&
	       s->epoch == reader->epoch && !s->reserved[0] && !s->reserved[1];
}

static int dump_capture(int fd, struct mib_dump_reader *reader,
			const struct gpon_mib_dump_entry *entry, bool body,
			unsigned int *length)
{
	struct gpon_mib_snapshot *s = &reader->snapshot;
	unsigned int total, offset, id;

	*s = (struct gpon_mib_snapshot){
		.class_id = entry->class_id, .instance = entry->instance,
		.attribute = entry->attribute, .epoch = reader->epoch,
		.op = body ? GPON_MIB_SNAPSHOT_BODY : GPON_MIB_SNAPSHOT_TAKE,
	};
	if (ioctl(fd, GPON_MIB_SNAPSHOT, s))
		return -1;
	if (!dump_snapshot_key(reader, entry, body ? GPON_MIB_SNAPSHOT_BODY : GPON_MIB_SNAPSHOT_TAKE))
		return dump_protocol_error();
	total = s->total_len;
	if (body) {
		if (s->snapshot_id || total > 32 || s->value_len != total ||
		    total != entry->body_len)
			return dump_protocol_error();
		memcpy(reader->table, s->value, total);
		*length = total;
		return 0;
	}
	id = s->snapshot_id;
	if (!id || total > sizeof(reader->table) || s->value_len || s->offset || s->length)
		return dump_protocol_error();
	for (offset = 0; offset < total;) {
		unsigned int n = total - offset;

		if (n > sizeof(s->value))
			n = sizeof(s->value);
		*s = (struct gpon_mib_snapshot){
			.class_id = entry->class_id, .instance = entry->instance,
			.attribute = entry->attribute, .epoch = reader->epoch,
			.op = GPON_MIB_SNAPSHOT_READ, .snapshot_id = id,
			.offset = offset, .length = n,
		};
		if (ioctl(fd, GPON_MIB_SNAPSHOT, s))
			return -1;
		if (!dump_snapshot_key(reader, entry, GPON_MIB_SNAPSHOT_READ) ||
		    s->snapshot_id != id || s->offset != offset || s->length != n ||
		    s->total_len != total || s->value_len != n)
			return dump_protocol_error();
		memcpy(reader->table + offset, s->value, n);
		offset += n;
	}
	*length = total;
	return 0;
}

static int dump_entry(int fd, struct mib_dump_reader *reader,
		      const struct gpon_mib_dump_entry *entry)
{
	const char *source = entry->flags & GPON_MIB_ATTR_RULE ? "profile" : "native";
	unsigned int length;

	if (!entry->class_id || entry->attribute > 16 || entry->reserved ||
	    (entry->flags & 0x80))
		return dump_protocol_error();
	if (!entry->attribute) {
		if (!(entry->flags & (GPON_MIB_INST_STATIC | GPON_MIB_INST_DYNAMIC |
				      GPON_MIB_INST_LOCAL | GPON_MIB_INST_HUAWEI)) ||
		    entry->width || entry->body_len > 32 ||
		    ((entry->flags & GPON_MIB_INST_MASKED) && (entry->known || entry->body_len)))
			return dump_protocol_error();
		reader->current_class = entry->class_id;
		reader->current_instance = entry->instance;
		reader->instance_masked = entry->flags & GPON_MIB_INST_MASKED;
		reader->instances++;
		printf("ME %u instance %u (0x%04x) source=", entry->class_id,
		       entry->instance, entry->instance);
		dump_sources(entry->flags);
		printf(" state=%s known=0x%04x\n",
		       reader->instance_masked ? "masked" : "present", entry->known);
		if (reader->instance_masked) {
			reader->masked++;
			return 0;
		}
		if (entry->flags & GPON_MIB_INST_OPAQUE) {
			if (dump_capture(fd, reader, entry, true, &length))
				return -1;
			printf("  body source=native length=%u value=", length);
			print_hex(stdout, reader->table, length);
			putchar('\n');
			reader->values++;
		}
		return ferror(stdout) ? -1 : 0;
	}
	if (entry->class_id != reader->current_class ||
	    entry->instance != reader->current_instance || reader->instance_masked ||
	    entry->known || entry->body_len ||
	    ((entry->flags & (GPON_MIB_ATTR_COUNTED | GPON_MIB_ATTR_STORED)) &&
	     !(entry->flags & GPON_MIB_ATTR_TABLE)))
		return dump_protocol_error();
	reader->attributes++;
	if (entry->flags & GPON_MIB_ATTR_MASKED) {
		printf("  attribute %u source=profile state=masked\n", entry->attribute);
		reader->masked++;
		return 0;
	}
	if (entry->flags & GPON_MIB_ATTR_UNAVAILABLE) {
		printf("  attribute %u source=%s state=unavailable width=%u\n",
		       entry->attribute, source, entry->width);
		reader->unavailable++;
		return 0;
	}
	if (entry->flags & GPON_MIB_ATTR_COUNTED) {
		printf("  attribute %u source=%s table state=counted-only row_width=%u\n",
		       entry->attribute, source, entry->width);
		reader->counted++;
		return 0;
	}
	if (entry->flags & GPON_MIB_ATTR_TABLE) {
		if (dump_capture(fd, reader, entry, false, &length))
			return -1;
		printf("  attribute %u source=%s table length=%u value=",
		       entry->attribute, source, length);
		print_hex(stdout, reader->table, length);
	} else {
		struct gpon_mib_query query = {
			.class_id = entry->class_id, .instance = entry->instance,
			.attribute = entry->attribute,
		};

		if (ioctl(fd, GPON_MIB_QUERY, &query))
			return -1;
		if (query.class_id != entry->class_id || query.instance != entry->instance ||
		    query.attribute != entry->attribute || query.offset || query.table ||
		    query.source != (entry->flags & GPON_MIB_ATTR_RULE ?
				     GPON_MIB_OVERRIDE : GPON_MIB_NATIVE))
			return dump_protocol_error();
		if (query.result) {
			printf("  attribute %u source=%s state=unavailable result=%u\n",
			       entry->attribute, source, query.result);
			reader->unavailable++;
			return 0;
		}
		if (!query.length || query.length != entry->width ||
		    query.length > sizeof(query.value))
			return dump_protocol_error();
		printf("  attribute %u source=%s scalar length=%u value=",
		       entry->attribute, source, query.length);
		print_hex(stdout, query.value, query.length);
	}
	if (entry->flags & GPON_MIB_ATTR_HIDDEN_UPLOAD)
		fputs(" upload=hidden", stdout);
	putchar('\n');
	reader->values++;
	return ferror(stdout) ? -1 : 0;
}

static int dump_mib(int argc, char **argv)
{
	struct mib_dump_reader *reader;
	struct gpon_mib_dump *page;
	unsigned int filter = 0, i;
	int fd = -1, ret = 1, saved;

	if (argc > 2 || (argc == 2 && (!number(argv[1], 65535, &filter) || !filter))) {
		usage(stderr);
		return 2;
	}
	reader = calloc(1, sizeof(*reader));
	if (!reader) {
		perror("Allocate OMCI dump");
		return 1;
	}
	page = &reader->page;
	fd = open(GPON_MIB_DEVICE, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		goto error;
	page->class_filter = filter;
	for (;;) {
		page->count = GPON_MIB_DUMP_BATCH;
		memset(page->entries, 0, sizeof(page->entries));
		if (ioctl(fd, GPON_MIB_DUMP, page))
			goto error;
		if (!page->epoch || page->class_filter != filter ||
		    page->count > GPON_MIB_DUMP_BATCH || page->status > GPON_MIB_DUMP_END ||
		    page->reserved || page->reserved2 || page->reserved3 ||
		    (reader->epoch && reader->epoch != page->epoch)) {
			dump_protocol_error();
			goto error;
		}
		if (!reader->epoch) {
			reader->epoch = page->epoch;
			reader->first_gen = page->value_gen;
		}
		reader->last_gen = page->value_gen;
		reader->dropped = page->rows_dropped;
		for (i = 0; i < page->count; i++) {
			unsigned long long key = dump_key(&page->entries[i]);

			if (key <= reader->last_key || dump_entry(fd, reader, &page->entries[i])) {
				if (key <= reader->last_key)
					dump_protocol_error();
				goto error;
			}
			reader->last_key = key;
		}
		if (page->status == GPON_MIB_DUMP_END)
			break;
		if (!page->count) {
			dump_protocol_error();
			goto error;
		}
		page->after_class = page->entries[page->count - 1].class_id;
		page->after_instance = page->entries[page->count - 1].instance;
		page->after_attribute = page->entries[page->count - 1].attribute;
	}
	/* A final metadata probe validates the session after its last value read. */
	*page = (struct gpon_mib_dump){.epoch = reader->epoch, .class_filter = filter,
		.after_class = 65535, .after_instance = 65535, .after_attribute = 16, .count = 1};
	if (ioctl(fd, GPON_MIB_DUMP, page))
		goto error;
	if (page->epoch != reader->epoch || page->count || page->status != GPON_MIB_DUMP_END ||
	    page->class_filter != filter || page->reserved || page->reserved2 || page->reserved3) {
		dump_protocol_error();
		goto error;
	}
	reader->last_gen = page->value_gen;
	reader->dropped = page->rows_dropped;
	printf("# enumeration=%s scope=declared-stored-local wildcard_instances=not-enumerated "
	       "instances=%lu attributes=%lu values=%lu unavailable=%lu counted_only=%lu masked=%lu "
	       "upload_rows_dropped=%u epoch=%u value_generation_start=%u value_generation_end=%u "
	       "values_sampled_over_time=yes\n",
	       reader->dropped ? "truncated" : "complete", reader->instances, reader->attributes,
	       reader->values, reader->unavailable, reader->counted, reader->masked,
	       reader->dropped, reader->epoch, reader->first_gen, reader->last_gen);
	ret = reader->dropped || ferror(stdout) ? 1 : 0;
	goto out;
error:
	saved = errno ? errno : EIO;
	fprintf(stderr, "Read OMCI MIB: %s\n", strerror(saved));
	printf("# enumeration=incomplete error=%d\n", saved);
out:
	if (fd >= 0)
		close(fd);
	free(reader);
	return ret;
}
