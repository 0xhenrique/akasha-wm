/*
 * akasha-test-ipc COMMAND: sends COMMAND to $AKASHA_SOCKET after shutting
 * down its own read side, so akasha's reply hits a closed socket (EPIPE).
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

int main(int argc, char *argv[]) {
	const char *path = getenv("AKASHA_SOCKET");
	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	if (argc != 2 || !path || strlen(path) >= sizeof(addr.sun_path)) {
		fprintf(stderr, "usage: akasha-test-ipc COMMAND (with AKASHA_SOCKET set)\n");
		return 2;
	}
	strcpy(addr.sun_path, path);
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0 || connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		perror("akasha-test-ipc: connect");
		return 1;
	}
	shutdown(fd, SHUT_RD);
	char line[4096];
	int len = snprintf(line, sizeof(line), "%s\n", argv[1]);
	if (len < 0 || (size_t)len >= sizeof(line) || write(fd, line, len) != len) {
		perror("akasha-test-ipc: write");
		return 1;
	}
	/* stay connected while akasha replies */
	usleep(300000);
	close(fd);
	return 0;
}
