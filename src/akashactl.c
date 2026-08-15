#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static int usage(void) {
	fprintf(stderr,
		"usage: akashactl <command> [args]\n"
		"commands: list, switch <name>, close [name], spawn <cmd>,\n"
		"          rename [old] <new>, next, prev, toggle, overlay, quit,\n"
		"          subscribe, or any action name (split-right, reload, ...)\n");
	return 2;
}

int main(int argc, char *argv[]) {
	if (argc < 2 || strcmp(argv[1], "-h") == 0) {
		return usage();
	}
	const char *path = getenv("AKASHA_SOCKET");
	if (!path) {
		fprintf(stderr, "akashactl: AKASHA_SOCKET not set\n");
		return 1;
	}

	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	if (strlen(path) >= sizeof(addr.sun_path)) {
		fprintf(stderr, "akashactl: socket path too long\n");
		return 1;
	}
	strcpy(addr.sun_path, path);
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0 || connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		perror("akashactl: connect");
		return 1;
	}

	char cmd[4096];
	size_t len = 0;
	/* "rename OLD NEW": the two names are tab-separated on the wire. */
	bool rename_two = strcmp(argv[1], "rename") == 0 && argc == 4;
	for (int i = 1; i < argc; i++) {
		const char *sep = i == 1 ? "" : (rename_two && i == 3) ? "\t" : " ";
		int n = snprintf(cmd + len, sizeof(cmd) - len, "%s%s", sep, argv[i]);
		if (n < 0 || (size_t)n >= sizeof(cmd) - len - 1) {
			fprintf(stderr, "akashactl: command too long\n");
			return 1;
		}
		len += n;
	}
	cmd[len++] = '\n';
	if (write(fd, cmd, len) != (ssize_t)len) {
		perror("akashactl: write");
		return 1;
	}

	bool streaming = strcmp(argv[1], "subscribe") == 0;
	FILE *in = fdopen(fd, "r");
	char line[4096];
	while (fgets(line, sizeof(line), in)) {
		if (strcmp(line, "ok\n") == 0) {
			if (!streaming) {
				return 0;
			}
			setvbuf(stdout, NULL, _IOLBF, 0);
			continue;
		}
		if (strncmp(line, "error\t", 6) == 0) {
			fprintf(stderr, "akashactl: %s", line + 6);
			return 1;
		}
		fputs(line, stdout);
	}
	return streaming ? 0 : 1;
}
