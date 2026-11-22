// SPDX-License-Identifier: GPL-2.0-only
/* Guest-only fixture. This translation unit is never installed in an APK. */
#define main production_dis_main
#include "gpon_dis_sync.c"
#undef main

static bool is_malta(void)
{
	char text[4096];
	const char *paths[] = { "/sys/firmware/devicetree/base/compatible", "/proc/cpuinfo" };
	for (unsigned i=0; i<2; ++i) {
		int fd = open(paths[i], O_RDONLY | O_CLOEXEC);
		if (fd < 0) continue;
		ssize_t n = read(fd, text, sizeof(text));
		close(fd);
		if (n > 0 && (memmem(text, n, "mti,malta", 9) || memmem(text, n, "MIPS Malta", 10)))
			return true;
	}
	return false;
}
static int no_barrier(int dir) { (void)dir; return 0; }

int main(int argc, char **argv)
{
	static const struct { const char *name, *command, *response; } steps[] = {
		{ "init", "41 restore\n", "restore 41 clear\n" },
		{ "disable", "41 1 disable 5445535400000001\n", "ack 41 1\n" },
		{ "restored-disabled", "42 restore\n", "restore 42 disabled 5445535400000001\n" },
		{ "enable", "42 1 enable 5445535400000001\n", "ack 42 1\n" },
		{ "restored-clear", "43 restore\n", "restore 43 clear\n" },
	};
	if (argc != 3 || geteuid() || !is_malta()) return 2;
	int (*barrier)(int);
	if (!strcmp(argv[1], "production")) barrier = flush_rootfs_data;
	else if (!strcmp(argv[1], "filesystem")) barrier = syncfs;
	else if (!strcmp(argv[1], "none")) barrier = no_barrier;
	else return 2;
	int dir = open(STORE, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (dir < 0 || check_store(dir) || flock(dir, LOCK_EX | LOCK_NB)) return 3;
	for (unsigned i=0; i<sizeof(steps)/sizeof(steps[0]); ++i) {
		if (strcmp(argv[2], steps[i].name)) continue;
		struct request r;
		char command[80], reply[96];
		strcpy(command, steps[i].command);
		if (parse(command, &r) || transact(dir, &r, reply, barrier)) return 3;
		if (strcmp(steps[i].response, reply)) {
			if (strstr(reply, " clear")) puts("UNEXPECTED CLEAR");
			else puts("Unexpected persistent state");
			return 4;
		}
		close(dir);
		puts("PASS internal protocol transaction");
		return 0;
	}
	return 2;
}
