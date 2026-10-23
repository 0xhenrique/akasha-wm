/*
 * The status line's slots, from akasha's config (IPC status-slots), drawn in
 * order on the left and right of the overlay's top edge. Built-in slots are
 * read while the overlay is open (status.c). exec slots run their command all
 * the time, every INTERVAL after the last run ended, so their value is fresh
 * when the overlay opens; the slot shows the last line the command printed.
 * A run that takes longer than STATUS_EXEC_TIMEOUT_MS is killed (with its
 * process group) and the slot is left empty until a run succeeds.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <glib.h>
#include "overlay.h"

/* What akasha's config.h has, for an akasha that doesn't answer status-slots */
static const char *const fallback[][3] = {
	{ "left", "cpu", "" }, { "left", "ram", "" }, { "left", "gpu", "" },
	{ "left", "disk", "/" }, { "left", "bat", "" }, { "right", "time", "%H:%M   %a %d %b" },
};

static uint64_t now_msec(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static bool is_exec(const struct slot *s) {
	return strcmp(s->name, "exec") == 0;
}

/* Stops a run: its process group is killed, the zombie reaped when it can be */
static void exec_stop(struct overlay *o, struct slot *s) {
	if (s->fd >= 0) {
		close(s->fd);
		s->fd = -1;
	}
	if (s->pid > 0) {
		kill(-s->pid, SIGKILL);
		if (waitpid(s->pid, NULL, WNOHANG) == 0 && o->n_zombies < LENGTH(o->zombies)) {
			/* not dead yet (uninterruptible sleep): reaped later */
			o->zombies[o->n_zombies++] = s->pid;
		}
		s->pid = 0;
	}
}

static void slots_clear(struct overlay *o) {
	for (size_t i = 0; i < o->n_slots; i++) {
		exec_stop(o, &o->slots[i]);
		free(o->slots[i].arg);
	}
	memset(o->slots, 0, sizeof(o->slots));
	o->n_slots = 0;
}

static void slot_add(struct slot *slots, size_t *n, const char *side, const char *name,
		const char *arg, int interval_ms) {
	if (*n == STATUS_SLOTS_MAX) {
		return;
	}
	struct slot *s = &slots[(*n)++];
	*s = (struct slot){ .right = strcmp(side, "right") == 0, .arg = strdup(arg),
		.interval_ms = interval_ms, .fd = -1 };
	snprintf(s->name, sizeof(s->name), "%s", name);
}

static bool slots_equal(const struct slot *a, size_t na, const struct slot *b, size_t nb) {
	if (na != nb) {
		return false;
	}
	for (size_t i = 0; i < na; i++) {
		if (a[i].right != b[i].right || strcmp(a[i].name, b[i].name) != 0 ||
				strcmp(a[i].arg, b[i].arg) != 0 || a[i].interval_ms != b[i].interval_ms) {
			return false;
		}
	}
	return true;
}

/* At start and on every reload; running commands are kept if nothing changed */
void slots_load(struct overlay *o) {
	char **lines = NULL;
	size_t n = 0;
	struct slot fresh[STATUS_SLOTS_MAX];
	size_t n_fresh = 0;
	if (ipc_request(o, "status-slots", &lines, &n)) {
		for (size_t i = 0; i < n; i++) {
			/* side<TAB>name<TAB>arg, or side<TAB>exec<TAB>ms<TAB>command */
			char *f[4] = { lines[i], "", "", "" };
			for (int k = 1; k < 4; k++) {
				char *tab = strchr(f[k - 1], '\t');
				if (!tab) {
					break;
				}
				*tab = '\0';
				f[k] = tab + 1;
			}
			bool exec = strcmp(f[1], "exec") == 0;
			int ms = exec ? atoi(f[2]) : 0;
			if (!exec || (ms > 0 && f[3][0])) {
				slot_add(fresh, &n_fresh, f[0], f[1], exec ? f[3] : f[2], ms);
			}
		}
	} else {
		for (size_t i = 0; i < LENGTH(fallback); i++) {
			slot_add(fresh, &n_fresh, fallback[i][0], fallback[i][1], fallback[i][2], 0);
		}
	}
	for (size_t i = 0; i < n; i++) {
		free(lines[i]);
	}
	free(lines);
	if (slots_equal(o->slots, o->n_slots, fresh, n_fresh)) {
		for (size_t i = 0; i < n_fresh; i++) {
			free(fresh[i].arg);
		}
		return;
	}
	slots_clear(o);
	memcpy(o->slots, fresh, n_fresh * sizeof(*fresh));
	o->n_slots = n_fresh;
	uint64_t now = now_msec();
	for (size_t i = 0; i < o->n_slots; i++) {
		o->slots[i].next_msec = now; /* exec: the first run right away */
	}
	if (o->visible) {
		slots_refresh(o);
	}
}

/* The built-in slots, read now (while the overlay is open) */
void slots_refresh(struct overlay *o) {
	status_tick(&o->status, "/");
	for (size_t i = 0; i < o->n_slots; i++) {
		struct slot *s = &o->slots[i];
		if (!is_exec(s)) {
			status_builtin(&o->status, "/", s->name, s->arg, s->value, sizeof(s->value));
		}
	}
}

/* Joins the shown values of one side */
void slots_text(struct overlay *o, bool right, char *buf, size_t size) {
	size_t len = 0;
	buf[0] = '\0';
	for (size_t i = 0; i < o->n_slots && len < size; i++) {
		struct slot *s = &o->slots[i];
		if (s->right == right && s->value[0]) {
			len += snprintf(buf + len, size - len, "%s%s", len ? "    " : "", s->value);
		}
	}
}

static void exec_start(struct slot *s) {
	int fds[2];
	if (pipe2(fds, O_CLOEXEC) < 0) {
		return;
	}
	pid_t pid = fork();
	if (pid < 0) {
		close(fds[0]);
		close(fds[1]);
		return;
	}
	if (pid == 0) {
		/* its own process group, so a timeout kills what it started too */
		setsid();
		signal(SIGPIPE, SIG_DFL);
		int null = open("/dev/null", O_RDONLY | O_CLOEXEC);
		if (null >= 0) {
			dup2(null, STDIN_FILENO);
		}
		dup2(fds[1], STDOUT_FILENO);
		execl("/bin/sh", "/bin/sh", "-c", s->arg, (char *)NULL);
		_exit(127);
	}
	close(fds[1]);
	fcntl(fds[0], F_SETFL, fcntl(fds[0], F_GETFL) | O_NONBLOCK);
	s->pid = pid;
	s->fd = fds[0];
	s->len = 0;
	s->last[0] = '\0';
	s->started_msec = now_msec();
}

/* The last line, as something pango can draw: control characters become
 * spaces, invalid UTF-8 is replaced, at most STATUS_VALUE_MAX bytes */
static bool exec_set_value(struct slot *s, const char *line) {
	char clean[sizeof(s->last)];
	size_t n = 0;
	for (const char *p = line; *p && n < sizeof(clean) - 1; p++) {
		clean[n++] = (unsigned char)*p < 0x20 || *p == 0x7f ? ' ' : *p;
	}
	while (n > 0 && clean[n - 1] == ' ') {
		n--;
	}
	clean[n] = '\0';
	char *valid = g_utf8_make_valid(clean, -1);
	const char *start = valid + strspn(valid, " ");
	size_t len = strlen(start);
	if (len >= sizeof(s->value)) {
		/* cut at a character boundary */
		len = sizeof(s->value) - 1;
		while (len > 0 && ((unsigned char)start[len] & 0xc0) == 0x80) {
			len--;
		}
	}
	char value[sizeof(s->value)];
	memcpy(value, start, len);
	value[len] = '\0';
	g_free(valid);
	bool changed = strcmp(value, s->value) != 0;
	memcpy(s->value, value, len + 1);
	return changed;
}

/* Reads what the command printed; true if the slot's value changed */
static bool exec_read(struct slot *s) {
	char chunk[4096];
	for (;;) {
		ssize_t n = read(s->fd, chunk, sizeof(chunk));
		if (n < 0 && errno == EINTR) {
			continue;
		}
		if (n < 0) {
			return false; /* EAGAIN, or an error: the run ends in exec_update */
		}
		if (n == 0) {
			close(s->fd);
			s->fd = -1;
			if (s->len > 0) {
				s->line[s->len] = '\0';
				memcpy(s->last, s->line, s->len + 1);
			}
			return false;
		}
		for (ssize_t i = 0; i < n; i++) {
			if (chunk[i] == '\n') {
				s->line[s->len] = '\0';
				if (s->len > 0) {
					memcpy(s->last, s->line, s->len + 1);
				}
				s->len = 0;
			} else if (s->len < sizeof(s->line) - 1) {
				s->line[s->len++] = chunk[i]; /* longer lines are cut */
			}
		}
	}
}

size_t slots_pollfds(struct overlay *o, struct pollfd *fds) {
	size_t n = 0;
	for (size_t i = 0; i < o->n_slots; i++) {
		if (o->slots[i].fd >= 0) {
			fds[n++] = (struct pollfd){ .fd = o->slots[i].fd, .events = POLLIN };
		}
	}
	return n;
}

/* Until the next thing to do: a run to start, a timeout, a zombie to reap */
int slots_poll_timeout(struct overlay *o) {
	int64_t timeout = -1;
	uint64_t now = now_msec();
	for (size_t i = 0; i < o->n_slots; i++) {
		struct slot *s = &o->slots[i];
		if (!is_exec(s)) {
			continue;
		}
		int64_t left;
		if (s->pid > 0 && s->fd < 0) {
			left = 100; /* output closed, process not gone yet */
		} else if (s->pid > 0) {
			left = (int64_t)(s->started_msec + STATUS_EXEC_TIMEOUT_MS) - (int64_t)now;
		} else {
			left = (int64_t)s->next_msec - (int64_t)now;
		}
		left = left < 0 ? 0 : left;
		timeout = timeout < 0 || left < timeout ? left : timeout;
	}
	if (o->n_zombies > 0 && (timeout < 0 || timeout > 1000)) {
		timeout = 1000;
	}
	return (int)timeout;
}

/* After poll: reads output, ends finished or hung runs, starts due ones */
void slots_dispatch(struct overlay *o, const struct pollfd *fds, size_t n) {
	bool changed = false;
	for (size_t i = 0; i < n; i++) {
		if (!fds[i].revents) {
			continue;
		}
		for (size_t j = 0; j < o->n_slots; j++) {
			if (o->slots[j].fd == fds[i].fd) {
				exec_read(&o->slots[j]);
				break;
			}
		}
	}
	uint64_t now = now_msec();
	for (size_t i = 0; i < o->n_slots; i++) {
		struct slot *s = &o->slots[i];
		if (!is_exec(s)) {
			continue;
		}
		if (s->pid > 0 && now >= s->started_msec + STATUS_EXEC_TIMEOUT_MS) {
			fprintf(stderr, "akasha-overlay: status command timed out: %s\n", s->arg);
			exec_stop(o, s);
			changed |= s->value[0] != '\0';
			s->value[0] = '\0';
			s->next_msec = now + s->interval_ms;
			continue;
		}
		if (s->pid > 0 && s->fd < 0 && waitpid(s->pid, NULL, WNOHANG) != 0) {
			/* done: the last line it printed is the slot */
			s->pid = 0;
			if (exec_set_value(s, s->last)) {
				changed = true;
				/* for tests and debugging scripts */
				if (getenv("AKASHA_STATUS_TRACE")) {
					fprintf(stderr, "akasha-overlay: status slot %zu: %s\n", i, s->value);
				}
			}
			s->next_msec = now + s->interval_ms;
		}
		if (s->pid == 0 && now >= s->next_msec) {
			exec_start(s);
			if (s->pid == 0) {
				s->next_msec = now + s->interval_ms; /* fork failed: try later */
			}
		}
	}
	for (size_t i = o->n_zombies; i-- > 0;) {
		if (waitpid(o->zombies[i], NULL, WNOHANG) != 0) {
			o->zombies[i] = o->zombies[--o->n_zombies];
		}
	}
	if (changed && o->visible) {
		render(o);
	}
}

void slots_finish(struct overlay *o) {
	slots_clear(o);
}
