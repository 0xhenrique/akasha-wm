/* akasha-test-status ROOT...: prints the overlay's status line read from each
 * ROOT in turn (fake /proc and /sys), so CPU use is measured between them.
 * akasha-test-status -slot NAME ARG ROOT: one built-in slot, or "(none)" */
#include <stdio.h>
#include <string.h>
#include "../../src/status.h"

int main(int argc, char **argv) {
	struct status s = { 0 };
	if (argc == 5 && strcmp(argv[1], "-slot") == 0) {
		char out[256];
		status_tick(&s, argv[4]);
		printf("%s\n", status_builtin(&s, argv[4], argv[2], argv[3], out, sizeof(out)) ?
			out : "(none)");
		status_finish(&s);
		return 0;
	}
	for (int i = 1; i < argc; i++) {
		char line[256];
		status_format(&s, argv[i], line, sizeof(line));
		printf("%s\n", line);
	}
	status_finish(&s);
	return 0;
}
