#define _GNU_SOURCE
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/pidfd.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "akasha.h"

/* akasha blocks some signals for its signalfd and ignores SIGPIPE, so
 * children shouldn't inherit that (ignored signals survive exec) */
void child_reset_signals(void) {
	sigset_t set;
	sigemptyset(&set);
	sigprocmask(SIG_SETMASK, &set, NULL);
	signal(SIGPIPE, SIG_DFL);
}

static time_t now_sec(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec;
}

static void overlay_launch(struct akasha_server *server);

static int handle_restart_timer(void *data) {
	overlay_launch(data);
	return 0;
}

static void schedule_restart(struct akasha_server *server, const char *why) {
	int delay = 1 << (server->overlay_failures < 5 ? server->overlay_failures : 5);
	if (delay > 30) {
		delay = 30;
	}
	server->overlay_failures++;
	alog("overlay %s; restarting in %ds", why, delay);
	wl_event_source_timer_update(server->overlay_timer, delay * 1000);
}

static int handle_overlay_exit(int fd, uint32_t mask, void *data) {
	struct akasha_server *server = data;
	int status = 0;
	waitpid(server->overlay_pid, &status, 0);
	wl_event_source_remove(server->overlay_source);
	server->overlay_source = NULL;
	close(fd);
	server->overlay_pid = 0;
	if (server->shutting_down) {
		return 0;
	}
	if (now_sec() - server->overlay_started >= 30) {
		server->overlay_failures = 0;
	}
	char why[64];
	if (WIFSIGNALED(status)) {
		snprintf(why, sizeof(why), "killed by signal %d", WTERMSIG(status));
	} else {
		snprintf(why, sizeof(why), "exited with status %d", WEXITSTATUS(status));
	}
	schedule_restart(server, why);
	return 0;
}

static void overlay_launch(struct akasha_server *server) {
	pid_t pid = fork();
	if (pid < 0) {
		schedule_restart(server, "could not be started");
		return;
	}
	if (pid == 0) {
		setsid();
		child_reset_signals();
		execlp(server->overlay_path, server->overlay_path, (char *)NULL);
		_exit(127);
	}
	int fd = pidfd_open(pid, 0);
	if (fd < 0) {
		alog("overlay started, but it can't be supervised (no pidfd)");
		return;
	}
	server->overlay_pid = pid;
	server->overlay_started = now_sec();
	server->overlay_source = wl_event_loop_add_fd(wl_display_get_event_loop(server->wl_display),
		fd, WL_EVENT_READABLE, handle_overlay_exit, server);
}

/* Prefers the overlay next to the akasha binary, so a build directory runs its own */
void overlay_start(struct akasha_server *server) {
	if (!overlay) {
		return;
	}
	snprintf(server->overlay_path, sizeof(server->overlay_path), "%s", overlay);
	char path[sizeof(server->overlay_path)];
	ssize_t len = readlink("/proc/self/exe", path, sizeof(path) - 1);
	char *slash = len > 0 ? memrchr(path, '/', len) : NULL;
	if (slash && (size_t)(slash - path) + 1 + strlen(overlay) < sizeof(path)) {
		strcpy(slash + 1, overlay);
		if (access(path, X_OK) == 0) {
			memcpy(server->overlay_path, path, sizeof(path));
		}
	}
	server->overlay_timer = wl_event_loop_add_timer(
		wl_display_get_event_loop(server->wl_display), handle_restart_timer, server);
	overlay_launch(server);
}

void overlay_stop(struct akasha_server *server) {
	if (server->overlay_timer) {
		wl_event_source_remove(server->overlay_timer);
		server->overlay_timer = NULL;
	}
	if (server->overlay_pid) {
		wl_event_source_remove(server->overlay_source);
		kill(server->overlay_pid, SIGTERM);
		waitpid(server->overlay_pid, NULL, 0);
		server->overlay_pid = 0;
	}
}
