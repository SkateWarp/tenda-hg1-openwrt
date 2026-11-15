#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

static void require(int condition, const char *operation)
{
	if (!condition) {
		fprintf(stderr, "%s failed (errno %d)\n", operation, errno);
		exit(EXIT_FAILURE);
	}
}

int main(int argc, char **argv)
{
	struct stat status;
	int index;
	int fd;
	char actual;
	const char expected = 'w';

	require(argc == 2, "test directory argument");
	require(chdir(argv[1]) == 0, "enter test directory");
	for (index = 0; index < 64; index++) {
		fd = open("source", O_CREAT | O_EXCL | O_WRONLY, 0600);
		require(fd >= 0, "create source");
		require(write(fd, &expected, sizeof(expected)) == sizeof(expected), "write source");
		require(close(fd) == 0, "close source");
		require(renameat2(AT_FDCWD, "source", AT_FDCWD, "destination",
				 RENAME_WHITEOUT) == 0, "rename with whiteout");
		require(lstat("source", &status) == 0, "stat whiteout");
		require(S_ISCHR(status.st_mode) && status.st_rdev == makedev(0, 0),
			"whiteout type and device");
		fd = open("destination", O_RDONLY);
		require(fd >= 0, "open destination");
		require(read(fd, &actual, sizeof(actual)) == sizeof(actual), "read destination");
		require(actual == expected, "destination content");
		require(close(fd) == 0, "close destination");
		require(unlink("source") == 0, "remove whiteout");
		require(unlink("destination") == 0, "remove destination");
	}
	require(mknod("ordinary-node", S_IFCHR | 0600, makedev(1, 3)) == 0,
		"create ordinary node");
	require(lstat("ordinary-node", &status) == 0, "stat ordinary node");
	require(S_ISCHR(status.st_mode) && status.st_rdev == makedev(1, 3),
		"ordinary node type and device");
	require(unlink("ordinary-node") == 0, "remove ordinary node");
	printf("JFFS2_WHITEOUT_ITERATIONS=%d\nJFFS2_ORDINARY_NODE_PASS\n", index);
	return EXIT_SUCCESS;
}
