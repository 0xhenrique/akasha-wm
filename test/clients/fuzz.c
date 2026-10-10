/*
 * akasha-test-fuzz config SEED N CONFIG_FILE | ipc SEED N
 *
 * Mutation fuzzing of the two parsers that read text from outside, run
 * against a live akasha under the sanitizers (the harness fails on any
 * report). config: writes N mutated config files and reloads each. ipc: sends
 * N mutated commands, one connection each, plus raw junk. Lines that would
 * start programs, quit, kill processes or unplug outputs are never sent.
 * Same SEED, same run: "fuzz: seed S case I" before each case tells which;
 * FUZZ_SAVE=PREFIX keeps each config case as PREFIX.I.
 */
#define _GNU_SOURCE
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static uint64_t state;

static uint64_t rnd(void) {
	state ^= state << 13;
	state ^= state >> 7;
	state ^= state << 17;
	return state;
}

static size_t pick(size_t n) {
	return n ? rnd() % n : 0;
}

static const char *const config_corpus[] = {
	"modkey super", "modkey alt", "modkey ctrl",
	"bind MOD+Return spawn foot", "bind MOD+x r t split-right", "bind Next next",
	"bind Super+Shift+Tab prev", "bind MOD+c MOD+c MOD+c MOD+c pane-only",
	"unbind MOD+b", "unbind MOD+x k",
	"background #121218", "border 2 #3a6ccc", "border 0 #ffffffff",
	"repeat 25 600", "cursor Adwaita 32", "cursor default",
	"rule title=\"Picture-in-Picture\" float", "rule app_id=*splash* background",
	"rule app_id=\"a b\" title=c* float",
	"xwayland lazy",
	"keyboard layout=us,br variant=,abnt2 options=grp:alt_shift_toggle",
	"keyboard layout=us",
	"input type:touchpad tap on natural-scroll on dwt on",
	"input * accel-profile flat accel-speed 0.0",
	"input Some_Mouse left-handed on scroll-method edge click-method clickfinger",
	"output * scale 1.25 position 0,0", "output HEADLESS-1 mode 1280x720@60 transform 90",
	"output HEADLESS-1 enable transform normal scale 1",
	"shelf keep-on-lock", "shelf clear-on-lock",
	"# a comment", "border 2 #3a6ccc  # colour",
};

static const char *const ipc_corpus[] = {
	"list", "layers", "actions", "switch one", "switch two", "rename one\tuno",
	"rename uno\tone", "rename two\t", "rename x", "close nosuch", "next", "prev", "toggle",
	"split-right", "split-below", "pane-close", "pane-only", "pane-next", "pane-swap",
	"pane-grow", "pane-shrink", "focus-left", "focus-right", "focus-up", "focus-down",
	"fullscreen", "layout-undo", "layout-redo", "layout-save a", "layout-load a",
	"layout-save", "layout-load", "other-pane two", "other-pane", "pane-dedicate",
	"overlay", "overlay commands", "overlay other", "shelf-clear", "power on",
	"power toggle", "reload", "pong 1", "kill nosuch", "subscribe", "rename one\t\t\t",
};

/* never run: they'd start programs, quit, kill processes, unplug outputs */
static const char *const banned[] = {
	"spawn", "quit", "kill!", "headless-", "autostart",
};

static bool allowed(const char *line) {
	line += strspn(line, " \t");
	for (size_t i = 0; i < sizeof(banned) / sizeof(banned[0]); i++) {
		if (strncmp(line, banned[i], strlen(banned[i])) == 0) {
			return false;
		}
	}
	/* "bind KEY spawn x" is fine: nothing presses the key */
	return true;
}

static const char *const numbers[] = {
	"-1", "0", "2147483648", "99999999999999999999", "1e309", "nan", "-0", "0x10", "", "512",
	"513", "-2147483649", "1.", ".5",
};

/* One mutation of line (in place, at most size bytes) */
static void mutate(char *line, size_t size) {
	size_t len = strlen(line);
	char tmp[8192];
	switch (pick(9)) {
	case 0: /* flip a byte */
		if (len) {
			line[pick(len)] ^= 1 << pick(8);
		}
		break;
	case 1: { /* insert a troublesome byte */
		static const char set[] = " \t#=,:+\"*\\'x\x7f\x01\xff\xc3";
		size_t at = pick(len + 1);
		if (len + 2 < size) {
			memmove(line + at + 1, line + at, len - at + 1);
			line[at] = set[pick(sizeof(set) - 1)];
		}
		break;
	}
	case 2: /* delete a span */
		if (len) {
			size_t at = pick(len), n = 1 + pick(len - at);
			memmove(line + at, line + at + n, len - at - n + 1);
		}
		break;
	case 3: /* truncate */
		line[pick(len + 1)] = '\0';
		break;
	case 4: { /* a long run */
		size_t at = pick(len + 1), n = 1 + pick(5000);
		if (len + n + 1 < size) {
			memmove(line + at + n, line + at, len - at + 1);
			memset(line + at, "a #\t\""[pick(5)], n);
		}
		break;
	}
	case 5: { /* replace the first number with an extreme */
		char *d = strpbrk(line, "0123456789");
		if (d) {
			size_t n = strspn(d, "0123456789.");
			snprintf(tmp, sizeof(tmp), "%.*s%s%s", (int)(d - line), line,
				numbers[pick(sizeof(numbers) / sizeof(numbers[0]))], d + n);
			snprintf(line, size, "%s", tmp);
		}
		break;
	}
	case 6: { /* duplicate a word */
		char *sp = strchr(line, ' ');
		if (sp && len * 2 + 2 < size) {
			snprintf(tmp, sizeof(tmp), "%.*s%s", (int)(sp - line), line, sp);
			snprintf(tmp + strlen(tmp), sizeof(tmp) - strlen(tmp), "%s", sp);
			snprintf(line, size, "%s", tmp);
		}
		break;
	}
	case 7: /* drop the separators */
		for (char *p = line; *p; p++) {
			if (*p == ' ' && pick(2)) {
				*p = '\t';
			}
		}
		break;
	default: /* random bytes */
		for (size_t i = 0, n = pick(40); i < n && len + 2 < size; i++) {
			line[len++] = 1 + pick(255);
			line[len] = '\0';
		}
		break;
	}
}

static int connect_ipc(void) {
	const char *path = getenv("AKASHA_SOCKET");
	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	if (!path || strlen(path) >= sizeof(addr.sun_path)) {
		return -1;
	}
	strcpy(addr.sun_path, path);
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd >= 0 && connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

/* Sends data, reads until "ok"/"error" ends a line, EOF, or 2s of silence.
 * Returns false if akasha couldn't be reached at all. */
static bool exchange(const char *data, size_t len) {
	int fd = connect_ipc();
	if (fd < 0) {
		return false;
	}
	for (size_t off = 0; off < len;) {
		ssize_t n = send(fd, data + off, len - off, MSG_NOSIGNAL);
		if (n <= 0) {
			break;
		}
		off += n;
	}
	shutdown(fd, SHUT_WR);
	char buf[4096];
	struct pollfd p = { .fd = fd, .events = POLLIN };
	while (poll(&p, 1, 2000) > 0) {
		ssize_t n = read(fd, buf, sizeof(buf));
		if (n <= 0) {
			break;
		}
		/* subscribed: events would keep coming */
		if (n >= 3 && memcmp(buf + n - 3, "ok\n", 3) == 0) {
			break;
		}
	}
	close(fd);
	return true;
}

static int fuzz_config(uint64_t seed, int n, const char *path) {
	size_t nc = sizeof(config_corpus) / sizeof(config_corpus[0]);
	for (int i = 0; i < n; i++) {
		fprintf(stderr, "fuzz: seed %llu case %d\n", (unsigned long long)seed, i);
		FILE *f = fopen(path, "w");
		if (!f) {
			return 1;
		}
		for (size_t l = 0, lines = 1 + pick(20); l < lines; l++) {
			char line[8192];
			snprintf(line, sizeof(line), "%s", config_corpus[pick(nc)]);
			for (size_t m = 0, muts = pick(4); m < muts; m++) {
				mutate(line, sizeof(line));
			}
			/* a line ends at a newline: keep what follows one from being a line of its own */
			line[strcspn(line, "\n\r")] = '\0';
			if (allowed(line)) {
				fprintf(f, "%s\n", line);
			}
		}
		fclose(f);
		/* FUZZ_SAVE=PREFIX keeps every case as PREFIX.N, to replay one */
		const char *save = getenv("FUZZ_SAVE");
		if (save) {
			char cmd[4096];
			snprintf(cmd, sizeof(cmd), "cp '%s' '%s.%d'", path, save, i);
			if (system(cmd) != 0) {
				return 1;
			}
		}
		if (!exchange("reload\n", 7)) {
			fprintf(stderr, "fuzz: akasha gone after config case %d\n", i);
			return 1;
		}
	}
	return 0;
}

static int fuzz_ipc(uint64_t seed, int n) {
	size_t nc = sizeof(ipc_corpus) / sizeof(ipc_corpus[0]);
	for (int i = 0; i < n; i++) {
		fprintf(stderr, "fuzz: seed %llu case %d\n", (unsigned long long)seed, i);
		char line[8192];
		size_t len;
		if (pick(20) == 0) { /* raw junk, newlines and NULs included */
			len = pick(6000);
			for (size_t j = 0; j < len; j++) {
				line[j] = pick(256);
			}
			line[len] = '\0';
			for (size_t j = 0; j < len; j++) {
				if (line[j] == '\n') {
					line[j] = 'x'; /* one line, else junk could start a banned one */
				}
			}
		} else {
			snprintf(line, sizeof(line), "%s", ipc_corpus[pick(nc)]);
			for (size_t m = 0, muts = pick(4); m < muts; m++) {
				mutate(line, sizeof(line));
			}
			line[strcspn(line, "\n")] = '\0';
			len = strlen(line);
		}
		if (!allowed(line)) {
			continue;
		}
		line[len++] = '\n';
		if (!exchange(line, len)) {
			fprintf(stderr, "fuzz: akasha gone after ipc case %d\n", i);
			return 1;
		}
	}
	return 0;
}

int main(int argc, char *argv[]) {
	if (argc < 4) {
		fprintf(stderr, "usage: akasha-test-fuzz config SEED N FILE | ipc SEED N\n");
		return 2;
	}
	uint64_t seed = strtoull(argv[2], NULL, 10);
	state = seed ? seed : 1;
	int n = atoi(argv[3]);
	if (strcmp(argv[1], "config") == 0 && argc > 4) {
		return fuzz_config(seed, n, argv[4]);
	}
	if (strcmp(argv[1], "ipc") == 0) {
		return fuzz_ipc(seed, n);
	}
	return 2;
}
