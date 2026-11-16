// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "gpon_omci_mib_abi.h"

#ifndef GPON_MIB_CONFIG
#define GPON_MIB_CONFIG "/etc/omci-mib.conf"
#endif
#ifndef GPON_MIB_LOCK
#define GPON_MIB_LOCK "/var/lock/omci-mib.lock"
#endif

_Static_assert(sizeof(struct gpon_mib_rule) == 12, "OMCI rule ABI size");
_Static_assert(sizeof(struct gpon_mib_query) == 272, "OMCI query ABI size");

static void usage(FILE *out)
{
	fputs("Usage: omci-mib list | reload\n"
	      "       omci-mib dump [CLASS]\n"
	      "       omci-mib get CLASS INSTANCE ATTRIBUTE [OFFSET]\n"
	      "       omci-mib create CLASS INSTANCE\n"
	      "       omci-mib set CLASS INSTANCE ATTRIBUTE HEX\n"
	      "       omci-mib table CLASS INSTANCE ATTRIBUTE HEX\n"
	      "       omci-mib delete|revert CLASS INSTANCE [ATTRIBUTE]\n",
	      out);
}

static bool number(const char *text, unsigned int limit, unsigned int *value)
{
	char *end;
	unsigned long n;

	if (*text < '0' || *text > '9')
		return false;
	errno = 0;
	n = strtoul(text, &end, text[0] == '0' && (text[1] | 0x20) == 'x' ? 16 : 10);
	if (errno || *end || n > limit)
		return false;
	*value = n;
	return true;
}

static int nibble(unsigned char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	c |= 0x20;
	return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static bool parse_value(const char *text, struct gpon_mib_rule *rule,
			unsigned char *value)
{
	size_t i, length = strlen(text);
	unsigned int limit = rule->action == GPON_MIB_VALUE ? 25 : GPON_MIB_MAX_DATA;

	if (rule->action == GPON_MIB_TABLE && !strcmp(text, "-"))
		return true;
	if (!length || length % 2 || length / 2 > limit)
		return false;
	for (i = 0; i < length / 2; i++) {
		int high = nibble(text[i * 2]), low = nibble(text[i * 2 + 1]);

		if (high < 0 || low < 0)
			return false;
		value[i] = high << 4 | low;
	}
	rule->length = length / 2;
	return true;
}

static bool parse_rule(int argc, char **argv, struct gpon_mib_rule *rule,
		       unsigned char *value)
{
	unsigned int class_id, instance, attribute = 0;

	if (argc < 3 || argc > 5 || !number(argv[1], 65535, &class_id) || !class_id ||
	    !number(argv[2], 65535, &instance))
		return false;
	if (argc >= 4 && (!number(argv[3], 16, &attribute) || !attribute))
		return false;
	*rule = (struct gpon_mib_rule){
		.class_id = class_id, .instance = instance, .attribute = attribute,
	};
	if (!strcmp(argv[0], "create") && argc == 3)
		rule->action = GPON_MIB_PRESENT;
	else if (!strcmp(argv[0], "delete") && argc <= 4)
		rule->action = GPON_MIB_HIDE;
	else if (!strcmp(argv[0], "revert") && argc <= 4)
		rule->action = 0;
	else if (argc == 5 && (!strcmp(argv[0], "set") || !strcmp(argv[0], "table"))) {
		rule->action = !strcmp(argv[0], "set") ? GPON_MIB_VALUE : GPON_MIB_TABLE;
		return parse_value(argv[4], rule, value);
	} else {
		return false;
	}
	return true;
}

static int compare_rules(const void *left, const void *right)
{
	const struct gpon_mib_rule *a = left, *b = right;

	if (a->class_id != b->class_id)
		return (int)a->class_id - b->class_id;
	if (a->instance != b->instance)
		return (int)a->instance - b->instance;
	return (int)a->attribute - b->attribute;
}

static void remove_rule(struct gpon_mib_profile *profile, unsigned int index)
{
	struct gpon_mib_rule old = profile->rules[index];
	unsigned int i, end = old.offset + old.length;

	profile->count--;
	memmove(profile->rules + index, profile->rules + index + 1,
		(profile->count - index) * sizeof(old));
	memset(&profile->rules[profile->count], 0, sizeof(old));
	if (!old.length)
		return;
	memmove(profile->data + old.offset, profile->data + end, profile->data_size - end);
	profile->data_size -= old.length;
	for (i = 0; i < profile->count; i++)
		if (profile->rules[i].length && profile->rules[i].offset >= end)
			profile->rules[i].offset -= old.length;
}

static int profile_edit(struct gpon_mib_profile *profile, struct gpon_mib_rule rule,
			const unsigned char *value, bool replace)
{
	unsigned int i;

	for (i = 0; i < profile->count; i++)
		if (!compare_rules(&profile->rules[i], &rule))
			break;
	if (i < profile->count) {
		if (!replace) {
			errno = EEXIST;
			return -1;
		}
		remove_rule(profile, i);
	}
	if (!rule.action)
		return 0;
	if (profile->count == GPON_MIB_MAX_RULES ||
	    rule.length > GPON_MIB_MAX_DATA - profile->data_size) {
		errno = ENOSPC;
		return -1;
	}
	if (rule.length) {
		rule.offset = profile->data_size;
		memcpy(profile->data + rule.offset, value, rule.length);
		profile->data_size += rule.length;
	}
	profile->rules[profile->count++] = rule;
	qsort(profile->rules, profile->count, sizeof(rule), compare_rules);
	return 0;
}

static int load_profile(struct gpon_mib_profile *profile, unsigned char *value)
{
	FILE *file = fopen(GPON_MIB_CONFIG, "re");
	char *line = NULL;
	size_t capacity = 0;
	unsigned int line_no = 0;
	struct stat st;
	ssize_t length;
	int rc = -1;

	if (!file)
		return errno == ENOENT ? 0 : -1;
	if (fstat(fileno(file), &st))
		goto out;
	if (!S_ISREG(st.st_mode) || st.st_size > 2 * GPON_MIB_MAX_DATA + 8192) {
		errno = EFBIG;
		goto out;
	}
	while ((length = getline(&line, &capacity, file)) >= 0) {
		struct gpon_mib_rule rule;
		char *argv[5], *rest, *word;
		int argc = 0;

		line_no++;
		if (memchr(line, '\0', length))
			goto invalid;
		word = strtok_r(line, " \t\r\n", &rest);
		if (!word || *word == '#')
			continue;
		while (word && argc < 5) {
			argv[argc++] = word;
			word = strtok_r(NULL, " \t\r\n", &rest);
		}
		if (word || !parse_rule(argc, argv, &rule, value) || !rule.action)
			goto invalid;
		if (profile_edit(profile, rule, value, false))
			goto invalid;
	}
	if (!ferror(file))
		rc = 0;
out:
	{
		int saved = errno;

		free(line);
		fclose(file);
		errno = saved;
	}
	return rc;
invalid:
	fprintf(stderr, "%s line %u is invalid or exceeds the profile limits\n",
		GPON_MIB_CONFIG, line_no);
	errno = EINVAL;
	goto out;
}

static void print_hex(FILE *file, const unsigned char *value, unsigned int length)
{
	unsigned int i;

	if (!length)
		fputc('-', file);
	for (i = 0; i < length; i++)
		fprintf(file, "%02x", value[i]);
}

static void print_profile(FILE *file, const struct gpon_mib_profile *profile)
{
	unsigned int i;

	for (i = 0; i < profile->count; i++) {
		const struct gpon_mib_rule *rule = &profile->rules[i];
		const char *verb = "delete";

		switch (rule->action) {
		case GPON_MIB_PRESENT: verb = "create"; break;
		case GPON_MIB_VALUE: verb = "set"; break;
		case GPON_MIB_TABLE: verb = "table"; break;
		}
		fprintf(file, "%s %u %u", verb, rule->class_id, rule->instance);
		if (rule->attribute)
			fprintf(file, " %u", rule->attribute);
		if (rule->action == GPON_MIB_VALUE || rule->action == GPON_MIB_TABLE) {
			fputc(' ', file);
			print_hex(file, profile->data + rule->offset, rule->length);
		}
		fputc('\n', file);
	}
}

static int save_profile(const struct gpon_mib_profile *profile)
{
	char pathname[] = GPON_MIB_CONFIG ".XXXXXX";
	int fd = mkstemp(pathname), rc = -1, saved;
	FILE *file;

	if (fd < 0)
		return -1;
	file = fdopen(fd, "w");
	if (!file) {
		saved = errno;
		close(fd);
		goto remove;
	}
	print_profile(file, profile);
	if (fflush(file) || ferror(file) || fsync(fd)) {
		saved = errno;
		fclose(file);
		goto remove;
	}
	if (!fclose(file) && !rename(pathname, GPON_MIB_CONFIG))
		rc = 0;
	saved = errno;
remove:
	if (rc)
		unlink(pathname);
	errno = saved;
	return rc;
}

static int apply_profile(int fd, const struct gpon_mib_profile *profile)
{
	size_t length = sizeof(*profile) + profile->data_size;
	ssize_t result;

	do {
		result = write(fd, profile, length);
	} while (result < 0 && errno == EINTR);
	if (result == (ssize_t)length)
		return 0;
	if (result >= 0)
		errno = EIO;
	return -1;
}

static int check_profile(int fd, const struct gpon_mib_profile *profile)
{
	unsigned int i;

	for (i = 0; i < profile->count; i++) {
		const struct gpon_mib_rule *rule = &profile->rules[i];

		if (ioctl(fd, GPON_MIB_CHECK, rule)) {
			fprintf(stderr, "OMCI class %u instance %u attribute %u: %s\n",
				rule->class_id, rule->instance, rule->attribute, strerror(errno));
			return -1;
		}
	}
	return 0;
}

static int get_attribute(int argc, char **argv)
{
	struct gpon_mib_query query = {};
	unsigned int cls, inst, attr, offset = 0, length;
	const char *source;
	int dev;

	if (argc < 4 || argc > 5 || !number(argv[1], 65535, &cls) || !cls ||
	    !number(argv[2], 65535, &inst) || !number(argv[3], 16, &attr) || !attr ||
	    (argc == 5 && !number(argv[4], UINT_MAX, &offset))) {
		usage(stderr);
		return 2;
	}
	query.class_id = cls;
	query.instance = inst;
	query.attribute = attr;
	query.offset = offset;
	dev = open(GPON_MIB_DEVICE, O_RDONLY | O_CLOEXEC);
	if (dev < 0 || ioctl(dev, GPON_MIB_QUERY, &query)) {
		perror("Read OMCI attribute");
		if (dev >= 0)
			close(dev);
		return 1;
	}
	close(dev);
	source = query.source == GPON_MIB_MASKED ? "deleted" :
		 query.source == GPON_MIB_OVERRIDE ? "profile" : "MIB";
	if (query.result) {
		printf("source=%s result=%u\n", source, query.result);
		return 1;
	}
	length = query.length > offset ? query.length - offset : 0;
	if (length > sizeof(query.value))
		length = sizeof(query.value);
	printf("source=%s %s length=%u offset=%u value=", source,
	       query.table ? "table" : "scalar", query.length, query.offset);
	print_hex(stdout, query.value, length);
	putchar('\n');
	return 0;
}

#include "omci-mib-dump.inc"

int main(int argc, char **argv)
{
	struct gpon_mib_profile *profile;
	unsigned char *value;
	struct gpon_mib_rule edit;
	bool list, reload, unavailable;
	int lock = -1, dev = -1, result = 1;

	if (argc < 2 || !strcmp(argv[1], "--help")) {
		usage(argc == 1 ? stderr : stdout);
		return argc == 1 ? 2 : 0;
	}
	argc--;
	argv++;
	if (!strcmp(argv[0], "get"))
		return get_attribute(argc, argv);
	if (!strcmp(argv[0], "dump"))
		return dump_mib(argc, argv);
	list = argc == 1 && !strcmp(argv[0], "list");
	reload = argc == 1 && !strcmp(argv[0], "reload");
	profile = calloc(1, sizeof(*profile) + GPON_MIB_MAX_DATA);
	value = malloc(GPON_MIB_MAX_DATA);
	if (!profile || !value) {
		perror("Allocate OMCI profile");
		goto done;
	}
	profile->version = GPON_MIB_ABI_VERSION;
	if (!list && !reload && !parse_rule(argc, argv, &edit, value)) {
		usage(stderr);
		result = 2;
		goto done;
	}
	lock = open(GPON_MIB_LOCK, O_CREAT | O_RDWR | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (lock < 0 || flock(lock, LOCK_EX)) {
		perror("Lock OMCI profile");
		goto done;
	}
	if (load_profile(profile, value)) {
		perror("Read OMCI profile");
		goto done;
	}
	if (list) {
		print_profile(stdout, profile);
		result = ferror(stdout) ? 1 : 0;
		goto done;
	}
	dev = open(GPON_MIB_DEVICE, O_WRONLY | O_CLOEXEC);
	unavailable = dev < 0 && (errno == ENOENT || errno == ENODEV);
	if (dev < 0 && (!unavailable || reload)) {
		perror("Open OMCI MIB");
		goto done;
	}
	if (!reload) {
		/* The parser's value buffer was also used to read the old file. */
		parse_rule(argc, argv, &edit, value);
		if (profile_edit(profile, edit, value, true)) {
			perror("Update OMCI profile");
			goto done;
		}
		if (dev >= 0 && check_profile(dev, profile))
			goto done;
		if (save_profile(profile)) {
			perror("Save OMCI profile");
			goto done;
		}
	}
	if (unavailable) {
		fputs("Saved OMCI profile for the next startup\n", stderr);
	} else if (apply_profile(dev, profile)) {
		perror(reload ? "Load OMCI profile" : "Saved OMCI profile, reload pending");
		goto done;
	}
	result = 0;
done:
	if (dev >= 0)
		close(dev);
	if (lock >= 0)
		close(lock);
	free(value);
	free(profile);
	return result;
}
