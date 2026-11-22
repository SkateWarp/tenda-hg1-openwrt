// SPDX-License-Identifier: GPL-2.0-only
/* Real host filesystem operations, with one chosen failing syscall per transaction. */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

enum fault { HEALTHY, SPACE, SYNC_FILE, RENAME, SYNC_DIR, MEDIA };
static enum fault inject;
static unsigned journal_writes;
static ssize_t storage_write(int fd, const void *p, size_t n)
{
	++journal_writes;
	if (inject == SPACE) { errno = ENOSPC; return -1; }
	return write(fd, p, n);
}
static int storage_fsync(int fd)
{
	struct stat s;
	assert(!fstat(fd, &s));
	if ((S_ISDIR(s.st_mode) && inject == SYNC_DIR) ||
	    (S_ISREG(s.st_mode) && inject == SYNC_FILE)) { errno = EIO; return -1; }
	return fsync(fd);
}
static int storage_rename(int d1, const char *p1, int d2, const char *p2)
{
	if (inject == RENAME) { errno = ENOSPC; return -1; }
	return renameat(d1, p1, d2, p2);
}
#define main helper_main
#define write storage_write
#define fsync storage_fsync
#define renameat storage_rename
#include "gpon_dis_sync.c"
#undef main
#undef write
#undef fsync
#undef renameat

static const char restore_cmd[] = "100 restore\n";
static const char disable_cmd[] = "100 1 disable 5445535400000001\n";
static const char enable_cmd[] = "100 2 enable 5445535400000001\n";
static const char other_cmd[] = "100 2 enable 5445535400000002\n";
static char answer[96];
static unsigned flush_count;
static bool mounted;

static int flush_under_test(int d)
{
	++flush_count;
	if (inject == MEDIA) { errno = EIO; return -1; }
	return mounted ? flush_rootfs_data(d) : 0;
}

static int run(int dir, const char *cmd)
{
	char buf[128];
	struct request r;
	assert(strlen(cmd) < sizeof(buf));
	strcpy(buf, cmd);
	answer[0] = 0;
	if (parse(buf, &r)) return -1;
	return transact(dir, &r, answer, flush_under_test);
}
static void expect(int d, const char *input, const char *reply)
{
	assert(run(d, input) == 0 && !strcmp(answer, reply));
}
static void refused(int d, const char *input)
{
	assert(run(d,input) == -1 && !*answer);
}
static void fresh(int d)
{
	unlinkat(d, RECORD, 0); unlinkat(d, STAGE, 0);
	inject = HEALTHY;
}
static void initial(int d)
{
	fresh(d);
	expect(d, restore_cmd, "restore 100 clear\n");
}
static void ordinary(int d)
{
	initial(d);
	expect(d, disable_cmd, "ack 100 1\n");
	expect(d, restore_cmd, "restore 100 disabled 5445535400000001\n");
	unsigned old = journal_writes;
	expect(d, disable_cmd, "ack 100 1\n");
	assert(journal_writes == old);
	refused(d, other_cmd);
	expect(d, enable_cmd, "ack 100 2\n");
	expect(d, restore_cmd, "restore 100 clear\n");
	old = journal_writes;
	expect(d, enable_cmd, "ack 100 2\n");
	unsigned prev = flush_count;
	expect(d, "100 idle\n", "");
	assert(flush_count == prev);
	assert(journal_writes == old);
	struct stat st; assert(!fstatat(d, RECORD, &st, 0));
	assert((st.st_mode & 07777) == 0600 && st.st_size == SIZE);
	refused(d, "0 restore\n"); refused(d, "100 0 enable 5445535400000001\n");
	refused(d, "100 force enable 5445535400000001\n");
	refused(d, "100 1 disable 544553540000000g\n"); refused(d, "100 idle\nsurplus");
	refused(d, "18446744073709551616 restore\n");
}
static void failures(int d)
{
	for (enum fault f=SPACE; f<=SYNC_DIR; ++f) {
		initial(d); inject=f; refused(d, disable_cmd);
		inject=HEALTHY; expect(d, disable_cmd, "ack 100 1\n");
		expect(d, restore_cmd, "restore 100 disabled 5445535400000001\n");
		inject=f; refused(d, enable_cmd);
		inject=HEALTHY;
		/* Failed replacement retains DIS unless rename completed. A subsequent
		 * authenticated request can retry either pending outcome. */
		if (f != SYNC_DIR) expect(d, restore_cmd, "restore 100 disabled 5445535400000001\n");
		expect(d, enable_cmd, "ack 100 2\n");
		expect(d, restore_cmd, "restore 100 clear\n");
	}
	initial(d); inject=RENAME; refused(d,disable_cmd);
	inject=HEALTHY; expect(d,restore_cmd,"restore 100 disabled 5445535400000001\n");
	initial(d); inject=RENAME; refused(d,disable_cmd);
	inject=HEALTHY; refused(d,other_cmd);
	expect(d,enable_cmd,"ack 100 2\n");
	expect(d,restore_cmd,"restore 100 clear\n");
	initial(d); inject=SPACE; refused(d,disable_cmd);
	inject=HEALTHY; refused(d,restore_cmd);
}
static void media_failures(int d)
{
	fresh(d); inject=MEDIA;
	refused(d,restore_cmd); /* Even an initial clear needs a completed media barrier. */
	inject=HEALTHY; expect(d,restore_cmd,"restore 100 clear\n");
	inject=MEDIA; refused(d,disable_cmd);
	inject=HEALTHY; expect(d,disable_cmd,"ack 100 1\n");
	inject=MEDIA; refused(d,disable_cmd); refused(d,restore_cmd);
	inject=HEALTHY; expect(d,restore_cmd,"restore 100 disabled 5445535400000001\n");
	inject=MEDIA; refused(d,enable_cmd);
	inject=HEALTHY; expect(d,enable_cmd,"ack 100 2\n");
	expect(d,restore_cmd,"restore 100 clear\n");
}
static void invalid_files(int d)
{
	initial(d);
	assert(!symlinkat("/dev/null",d,STAGE)); refused(d,restore_cmd);
	fresh(d);
	assert(!symlinkat("/dev/null",d,RECORD)); refused(d,restore_cmd);
	fresh(d);
	int fd=openat(d,RECORD,O_CREAT|O_EXCL|O_WRONLY,0600); assert(fd>=0);
	unsigned char bytes[SIZE]={0};
	assert(write(fd,bytes,SIZE)==SIZE); assert(!close(fd));
	refused(d,restore_cmd); refused(d,disable_cmd);
	fresh(d); expect(d,restore_cmd,"restore 100 clear\n");
	assert(!fchmodat(d,RECORD,0644,0)); refused(d,restore_cmd);
}
static void concurrent(const char *directory, int d)
{
	initial(d);
	pid_t kids[2];
	for (unsigned i=0;i<2;i++) {
		kids[i]=fork(); assert(kids[i]>=0);
		if (!kids[i]) {
			int own=open(directory,O_RDONLY|O_DIRECTORY);
			assert(own>=0 && !flock(own, LOCK_EX));
			expect(own,disable_cmd,"ack 100 1\n");
			close(own); _exit(0);
		}
	}
	for (unsigned i=0;i<2;i++) {
		int code; assert(waitpid(kids[i],&code,0)==kids[i] && WIFEXITED(code) && !WEXITSTATUS(code));
	}
	expect(d,restore_cmd,"restore 100 disabled 5445535400000001\n");
}
int main(int argc, char **argv)
{
	assert(argc==2 || (argc==3 && !strcmp(argv[2],"--mounted-jffs2")));
	mounted = argc==3;
	if (mounted) {
		int root=open("/overlay",O_RDONLY|O_DIRECTORY|O_NOFOLLOW);
		assert(root>=0 && !check_store(root));
		close(root);
	}
	int d=open(argv[1],O_DIRECTORY|O_NOFOLLOW|O_RDONLY);
	assert(d>=0 && check_store(d)==-1); /* Production rejects the host test filesystem. */
	ordinary(d); failures(d); media_failures(d); invalid_files(d); concurrent(argv[1],d);
	fresh(d); close(d);
	puts("PASS durable DIS journal: restore, ordering, retries, failures, corruption and concurrency");
}
