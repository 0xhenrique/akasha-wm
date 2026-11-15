#define _GNU_SOURCE
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/pidfd.h>
#include <sys/wait.h>
#include <unistd.h>
#include "akasha.h"

/*
 * The `wallpaper` config line, like sway's `output * bg`: akasha runs swaybg
 * (a layer-shell background client) with it, runs it again when the line or
 * the background colour change, and stops it on exit. Images are decoded
 * there, never in the compositor. It isn't restarted if it dies: the log
 * says so, and the next reload tries again.
 */
struct wallpaper_proc {
	struct wl_list link; /* server->wallpapers */
	struct akasha_server *server;
	pid_t pid;
	struct wl_event_source *source;
	char *key; /* what it was started with */
	bool stopping;
};

static void proc_free(struct wallpaper_proc *p) {
	if (p->server->wallpaper == p) {
		p->server->wallpaper = NULL;
	}
	wl_event_source_remove(p->source);
	wl_list_remove(&p->link);
	free(p->key);
	free(p);
}

static int handle_exit(int fd, uint32_t mask, void *data) {
	struct wallpaper_proc *p = data;
	int status = 0;
	waitpid(p->pid, &status, 0);
	if (!p->stopping) {
		if (WIFSIGNALED(status)) {
			alog("wallpaper: %s killed by signal %d", wallpaper_command, WTERMSIG(status));
		} else {
			alog("wallpaper: %s exited with status %d", wallpaper_command,
				WEXITSTATUS(status));
		}
	}
	proc_free(p);
	return 0;
}

static void proc_stop(struct wallpaper_proc *p) {
	if (p->server->wallpaper == p) {
		p->server->wallpaper = NULL;
	}
	if (!p->stopping) {
		p->stopping = true;
		kill(p->pid, SIGTERM);
	}
}

static void color_hex(const float c[4], char out[8]) {
	int v[3];
	for (int i = 0; i < 3; i++) {
		float x = c[i] < 0 ? 0 : c[i] > 1 ? 1 : c[i];
		v[i] = (int)(x * 255.0f + 0.5f);
	}
	snprintf(out, 8, "#%02x%02x%02x", v[0], v[1], v[2]);
}

/* After the config is (re)loaded: start, restart or stop swaybg to match it */
void wallpaper_apply(struct akasha_server *server) {
	const struct akasha_config *c = &server->config;
	char color[8];
	color_hex(c->bgcolor, color);
	char *key = NULL;
	if (c->wallpaper && asprintf(&key, "%s\t%s\t%s", c->wallpaper, c->wallpaper_mode,
			color) < 0) {
		key = NULL;
	}
	struct wallpaper_proc *running = server->wallpaper;
	if (running && key && strcmp(running->key, key) == 0) {
		free(key);
		return;
	}
	if (running) {
		proc_stop(running);
	}
	if (!key) {
		return;
	}
	pid_t pid = fork();
	if (pid < 0) {
		alog("wallpaper: cannot start %s", wallpaper_command);
		free(key);
		return;
	}
	if (pid == 0) {
		setsid();
		child_reset_signals();
		execlp(wallpaper_command, wallpaper_command, "-i", c->wallpaper,
			"-m", c->wallpaper_mode, "-c", color, (char *)NULL);
		_exit(127);
	}
	int fd = pidfd_open(pid, 0);
	if (fd < 0) {
		/* can't tell when it ends, so it can't be replaced either */
		kill(pid, SIGTERM);
		waitpid(pid, NULL, 0);
		alog("wallpaper: no pidfd, %s not started", wallpaper_command);
		free(key);
		return;
	}
	struct wallpaper_proc *p = calloc(1, sizeof(*p));
	p->server = server;
	p->pid = pid;
	p->key = key;
	p->source = wl_event_loop_add_fd(wl_display_get_event_loop(server->wl_display),
		fd, WL_EVENT_READABLE, handle_exit, p);
	close(fd); /* the event loop has its own copy */
	wl_list_insert(&server->wallpapers, &p->link);
	server->wallpaper = p;
}

pid_t wallpaper_pid(struct akasha_server *server) {
	return server->wallpaper ? server->wallpaper->pid : 0;
}

void wallpaper_init(struct akasha_server *server) {
	wl_list_init(&server->wallpapers);
}

void wallpaper_finish(struct akasha_server *server) {
	struct wallpaper_proc *p, *tmp;
	wl_list_for_each_safe(p, tmp, &server->wallpapers, link) {
		if (!p->stopping) {
			kill(p->pid, SIGTERM);
		}
		waitpid(p->pid, NULL, 0);
		proc_free(p);
	}
}
