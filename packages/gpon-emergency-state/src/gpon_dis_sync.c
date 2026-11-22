// SPDX-License-Identifier: GPL-2.0-only
/* Persist requests from the GPON activation FSM. No command-line interface can
 * synthesize a transition. The kernel owns the request until it accepts its ack. */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <linux/magic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#define RECORD ".gpon-dis-state"
#define STAGE ".gpon-dis-next"
#define ENDPOINT "/proc/gpon_dis_state"
#define STORE "/overlay"
#define SIZE 20

struct state { bool disabled; unsigned char sn[8]; };
enum action { IDLE, RESTORE, DISABLE, ENABLE };
struct request { enum action action; uint64_t epoch, cookie; struct state target; };

static int invalid(void) { errno = EINVAL; return -1; }
static int failed(int fd, int error) { close(fd); errno = error; return -1; }

static uint32_t checksum(const unsigned char *p, size_t n)
{
	uint32_t crc = UINT32_MAX;
	while (n--) {
		crc ^= *p++;
		for (int i = 0; i < 8; i++)
			crc = (crc >> 1) ^ ((crc & 1) ? UINT32_C(0xedb88320) : 0);
	}
	return ~crc;
}

static void encode(const struct state *s, unsigned char raw[SIZE])
{
	memcpy(raw, "GDIS\1\0\0\0", 8);
	raw[5] = s->disabled;
	memcpy(raw + 8, s->sn, 8);
	uint32_t crc = checksum(raw, 16);
	for (int i = 0; i < 4; i++) raw[16+i] = crc >> (8*i);
}

static int decode(const unsigned char *raw, struct state *s)
{
	unsigned char canonical[SIZE];
	if (raw[5] > 1) return invalid();
	s->disabled = raw[5];
	memcpy(s->sn, raw + 8, 8);
	if (!s->disabled && memcmp(s->sn, (unsigned char[8]){0}, 8)) return invalid();
	encode(s, canonical);
	if (memcmp(raw, canonical, SIZE)) return invalid();
	return 0;
}

static bool safe_regular(const struct stat *st)
{
	return S_ISREG(st->st_mode) && st->st_uid == geteuid() && (st->st_mode & 07777) == 0600;
}

/* An open descriptor pins the verified filesystem across mount namespace changes. */
static int check_store(int dir)
{
	struct stat st;
	struct statfs fs;
	if (fstat(dir, &st) || fstatfs(dir, &fs)) return -1;
	if (!S_ISDIR(st.st_mode) || st.st_ino != 1 || st.st_uid != 0 ||
	    st.st_mode & 0022 || fs.f_type != JFFS2_SUPER_MAGIC ||
	    (fs.f_flags & ST_RDONLY)) return invalid();
	/* A JFFS2 on any other MTD (for example one holding factory data)
	 * is outside this protocol even if it has been mounted at /overlay. */
	FILE *f = fopen("/proc/mtd", "re");
	char mtdname[96], expected[128];
	unsigned index;
	bool matches = false;
	if (!f) return -1;
	char entry[256];
	while (fgets(entry, sizeof(entry), f)) {
		if (sscanf(entry, "mtd%u: %*x %*x %95s", &index, mtdname) == 2 &&
		    !strcmp(mtdname, "\"rootfs_data\"") && makedev(31, index) == st.st_dev) {
			snprintf(expected, sizeof(expected), " - jffs2 /dev/mtdblock%u ", index);
			matches = true;
			break;
		}
	}
	fclose(f);
	if (!matches) return invalid();
	f = fopen("/proc/self/mountinfo", "re");
	if (!f) return -1;
	char *line = NULL;
	size_t n = 0;
	bool found = false;
	while (getline(&line, &n, f) >= 0) {
		unsigned maj, min;
		char root[12], target[16];
		if (sscanf(line, "%*u %*u %u:%u %11s %15s", &maj, &min, root, target) == 4 &&
		    makedev(maj, min) == st.st_dev && !strcmp(root, "/") && !strcmp(target, STORE) &&
		    strstr(line, expected)) {
			found = true;
			break;
		}
	}
	free(line);
	fclose(f);
	return found ? 0 : invalid();
}

/* Return 1 for an absent entry. A corrupt record never decodes as a clear state. */
static int read_state(int dir, const char *name, struct state *s)
{
	unsigned char raw[SIZE + 1];
	struct stat st;
	int fd = openat(dir, name, O_NOFOLLOW | O_NONBLOCK | O_RDONLY | O_CLOEXEC);
	if (fd < 0) return errno == ENOENT ? 1 : -1;
	if (fstat(fd, &st)) return failed(fd, errno);
	if (!safe_regular(&st) || st.st_size != SIZE) return failed(fd, EBADMSG);
	ssize_t n;
	do n = read(fd, raw, sizeof(raw)); while (n < 0 && errno == EINTR);
	int error = n < 0 ? errno : 0;
	close(fd);
	if (error) { errno = error; return -1; }
	if (n != SIZE || decode(raw, s)) { errno = EBADMSG; return -1; }
	return 0;
}

/* Never replace an untrusted directory entry. Stage may be left by a power cut. */
static int discard_stage(int dir)
{
	struct stat st;
	if (fstatat(dir, STAGE, &st, AT_SYMLINK_NOFOLLOW))
		return errno == ENOENT ? 0 : -1;
	if (!safe_regular(&st)) return invalid();
	return unlinkat(dir, STAGE, 0);
}

static int store_state(int dir, const struct state *s)
{
	unsigned char raw[SIZE];
	encode(s, raw);
	if (discard_stage(dir)) return -1;
	int fd = openat(dir, STAGE, O_CREAT | O_EXCL | O_NOFOLLOW | O_WRONLY | O_CLOEXEC, 0600);
	if (fd < 0) return -1;
	ssize_t n;
	do n = write(fd, raw, SIZE); while (n < 0 && errno == EINTR);
	if (n != SIZE) return failed(fd, n < 0 ? errno : EIO);
	if (fsync(fd)) return failed(fd, errno);
	if (close(fd) || renameat(dir, STAGE, dir, RECORD) || fsync(dir)) return -1;
	return 0;
}

static int confirmed(int dir, const struct state *s)
{
	struct state check;
	if (read_state(dir, RECORD, &check) || check.disabled != s->disabled ||
	    memcmp(check.sn, s->sn, 8)) return invalid();
	/* A previous invocation may have been interrupted after rename. */
	return fsync(dir);
}

static int number(const char *str, uint64_t *out)
{
	if (!*str || *str == '0') return invalid();
	for (const char *p = str; *p; ++p) if (*p < '0' || *p > '9') return invalid();
	errno = 0;
	*out = strtoull(str, NULL, 10);
	return errno ? -1 : 0;
}

static int parse(char *line, struct request *r)
{
	char *v[5]; unsigned n = 0;
	memset(r, 0, sizeof(*r));
	char *end = strchr(line, '\n');
	if (!end || end[1]) return invalid();
	*end = 0;
	while (line && n < 5) v[n++] = strsep(&line, " ");
	if (n < 2 || number(v[0], &r->epoch)) return invalid();
	if (n == 2) {
		if (!strcmp(v[1],"restore")) r->action = RESTORE;
		else if (!strcmp(v[1],"idle")) r->action = IDLE;
		else return invalid();
		return 0;
	}
	if (n != 4 || number(v[1], &r->cookie) || strlen(v[3]) != 16) return invalid();
	if (!strcmp(v[2],"disable")) r->action = DISABLE;
	else if (!strcmp(v[2],"enable")) r->action = ENABLE;
	else return invalid();
	r->target.disabled = r->action == DISABLE;
	for (int i = 0; i < 16; i++) {
		int c = (unsigned char)v[3][i];
		if (!isxdigit(c)) return invalid();
		int digit = isdigit(c) ? c-'0' : tolower(c)-'a'+10;
		r->target.sn[i/2] = (r->target.sn[i/2] << 4) | digit;
	}
	return 0;
}

static int restore(int dir, struct state *current)
{
	struct state next;
	int have = read_state(dir, RECORD, current);
	if (have < 0) return -1;
	int staged = read_state(dir, STAGE, &next);
	if (staged < 0) {
		/* A partial record could have been a disable. A known disabled state
		 * already satisfies that constraint; all other cases remain closed. */
		if (!have && current->disabled && errno == EBADMSG)
			return confirmed(dir, current);
		return -1;
	}
	if (!staged && next.disabled) {
		if (!have && current->disabled && memcmp(next.sn, current->sn, 8)) return invalid();
		/* The old pathname remains intact until the new restrictive record
		 * has reached storage. Re-creating STAGE here would lose that intent
		 * if power failed between an unlink and the next write. */
		int fd = openat(dir, STAGE, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
		if (fd < 0) return -1;
		if (fsync(fd)) return failed(fd, errno);
		if (close(fd) || renameat(dir, STAGE, dir, RECORD) || fsync(dir)) return -1;
		*current = next;
		return confirmed(dir, current);
	}
	if (have) {
		memset(current, 0, sizeof(*current));
		return store_state(dir, current);
	}
	/* An interrupted clear is never sufficient to undo a committed disable. */
	return confirmed(dir, current);
}

static int prepare_reply(int dir, const struct request *r, char reply[96])
{
	struct state s = {0};
	reply[0] = 0;
	if (r->action == IDLE) return 0;
	if (r->action == RESTORE) {
		if (restore(dir, &s)) return -1;
		if (s.disabled) {
			char hex[17];
			for (int i = 0; i < 8; ++i) snprintf(hex + i*2, 3, "%02x", s.sn[i]);
			snprintf(reply, 96, "restore %" PRIu64 " disabled %s\n", r->epoch, hex);
		} else snprintf(reply, 96, "restore %" PRIu64 " clear\n", r->epoch);
		return 0;
	}
	if (read_state(dir, RECORD, &s)) return invalid(); /* initialize through RESTORE */
	if (s.disabled && memcmp(s.sn, r->target.sn, 8)) return invalid();
	if (s.disabled == r->target.disabled) {
		/* After a lost acknowledgement the durable state can already match.
		 * A conflicting stage must not be allowed to resurrect an old DIS
		 * after a real, matching enable has been acknowledged. */
		struct state pending;
		int stage = read_state(dir, STAGE, &pending);
		if (stage < 0) return -1;
		if (!stage) {
			if (pending.disabled && memcmp(pending.sn, r->target.sn, 8)) return invalid();
			if (discard_stage(dir)) return -1;
		}
	} else {
		s = r->target;
		if (!s.disabled) memset(s.sn, 0, 8);
		if (store_state(dir, &s)) return -1;
	}
	if (confirmed(dir, &s)) return -1;
	snprintf(reply, 96, "ack %" PRIu64 " %" PRIu64 "\n", r->epoch, r->cookie);
	return 0;
}

/* JFFS2 fsync commits its nodes. A buffered MTD can still have pending
 * writes below the filesystem. Flush only the block device of the already
 * checked rootfs_data mount. Never read or write bytes through this fd. */
static int flush_rootfs_data(int dir)
{
	struct stat root, device;
	char path[64];

	if (fstat(dir, &root)) return -1;
	if (!S_ISDIR(root.st_mode) || major(root.st_dev) != 31) return invalid();
	snprintf(path, sizeof(path), "/dev/mtdblock%u", minor(root.st_dev));
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) return -1;
	if (fstat(fd, &device)) return failed(fd, errno);
	if (!S_ISBLK(device.st_mode) || device.st_rdev != root.st_dev)
		return failed(fd, ENODEV);
	if (fsync(fd)) return failed(fd, errno);
	return close(fd);
}

static int transact(int dir, const struct request *r, char reply[96], int (*flush)(int))
{
	int rc = prepare_reply(dir, r, reply);
	if (!rc && *reply && flush(dir)) {
		reply[0] = 0;
		return -1;
	}
	return rc;
}

static int sync_driver(void)
{
	struct statfs fs;
	struct stat st;
	struct request r;
	char line[128], reply[96];
	int result = -1;
	int dir = open(STORE, O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW);
	if (dir < 0) return -1;
	if (check_store(dir))
        return failed(dir, errno);
    if (flock(dir, LOCK_EX | LOCK_NB)) {
        /* A running helper will either acknowledge the request or leave
         * it pending for the driver to retry. Avoid stacking helpers. */
        if (errno == EWOULDBLOCK) {
            close(dir);
            return 0;
        }
        return failed(dir, errno);
    }
	int fd = open(ENDPOINT, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) return failed(dir, errno);
	if (fstat(fd, &st) || !safe_regular(&st) || fstatfs(fd, &fs) || fs.f_type != PROC_SUPER_MAGIC)
		goto done;
	ssize_t n;
	do n = read(fd, line, sizeof(line)-1); while (n < 0 && errno == EINTR);
	if (n <= 0 || n == sizeof(line)-1 || memchr(line, 0, n)) goto done;
	line[n] = 0;
	if (parse(line, &r) || transact(dir, &r, reply, flush_rootfs_data)) goto done;
	if (*reply) {
		/* A new descriptor also supports proc endpoints that are nonseekable.
		 * The writer rejects an epoch/cookie that became stale since the read. */
		close(fd);
		fd = open(ENDPOINT, O_WRONLY | O_NOFOLLOW | O_CLOEXEC);
		if (fd < 0) return failed(dir, errno);
		if (fstat(fd, &st) || !safe_regular(&st) || fstatfs(fd, &fs) || fs.f_type != PROC_SUPER_MAGIC)
			goto done;
		size_t bytes = strlen(reply);
		do n = write(fd, reply, bytes); while (n < 0 && errno == EINTR);
		if (n < 0 || (size_t)n != bytes) goto done;
	}
	result = 0;
done:
	close(fd);
	close(dir);
	return result;
}

int main(int argc, char **argv)
{
	if (argc != 2 || strcmp(argv[1], "sync") || geteuid()) return 2;
	if (sync_driver()) {
		fputs("The GPON emergency-stop state is unconfirmed.\n", stderr);
		return 1;
	}
	return 0;
}
