/* akasha-test-status ROOT...: prints the overlay's status line read from each
 * ROOT in turn (fake /proc and /sys), so CPU use is measured between them */
#include <stdio.h>
#include "../../src/status.h"

int main(int argc, char **argv) {
	struct status s = { 0 };
	for (int i = 1; i < argc; i++) {
		char line[256];
		status_format(&s, argv[i], line, sizeof(line));
		printf("%s\n", line);
	}
	status_finish(&s);
	return 0;
}
