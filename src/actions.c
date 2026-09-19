#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wlr/util/log.h>
#include "akasha.h"
#ifdef XWAYLAND
#include <xcb/xcb.h>
#endif

void spawn(struct akasha_server *server, const Arg *arg) {
	/* tells us later whether the user is still waiting for the window */
	const char *token = launch_new(server);
	/* Double fork so children are reparented to init and never become our zombies */
	pid_t pid = fork();
	if (pid < 0) {
		wlr_log_errno(WLR_ERROR, "fork failed");
		return;
	}
	if (pid == 0) {
		setsid();
		child_reset_signals();
		if (fork() == 0) {
#ifndef XWAYLAND
			unsetenv("DISPLAY");
#endif
			if (token) {
				setenv("XDG_ACTIVATION_TOKEN", token, true);
				setenv("DESKTOP_STARTUP_ID", token, true);
			}
			execl("/bin/sh", "/bin/sh", "-c", arg->s, (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	waitpid(pid, NULL, 0);
}

void buffer_toggle(struct akasha_server *server, const Arg *arg) {
	if (wl_list_length(&server->buffers) < 2) {
		return;
	}
	struct akasha_view *second =
		wl_container_of(server->buffers.next->next, second, link);
	buffer_show(second);
}

/* n/p rotate the focused pane through buffers no other pane shows */
void buffer_next(struct akasha_server *server, const Arg *arg) {
	struct akasha_view *view;
	wl_list_for_each_reverse(view, &server->buffers, link) {
		if (!view->pane) {
			buffer_show(view);
			return;
		}
	}
}

void buffer_prev(struct akasha_server *server, const Arg *arg) {
	struct akasha_view *current = buffer_current(server);
	struct akasha_view *next = buffer_first_hidden(server);
	if (!current || !next) {
		return;
	}
	wl_list_remove(&current->link);
	wl_list_insert(server->buffers.prev, &current->link);
	buffer_show(next);
}

/* arg: a buffer name, or the focused window */
void buffer_kill(struct akasha_server *server, const Arg *arg) {
	struct akasha_view *view = arg && arg->s ? buffer_by_name(server, arg->s) : server->focused;
	if (view) {
		view_close(view);
	}
}

/*
 * kill!: what Emacs does to a buffer's process. SIGTERM to the app behind the
 * buffer, SIGKILL if it's still there a few seconds later. It takes every
 * window of that process along (one xfce4-terminal process has them all).
 */
#define KILL_GRACE_MS 3000

struct pending_kill {
	struct wl_list link;
	struct akasha_server *server;
	int pidfd;
	pid_t pid;
	struct wl_event_source *timer;
	struct wl_event_source *exited;
};

static void pending_kill_free(struct pending_kill *k) {
	wl_event_source_remove(k->timer);
	wl_event_source_remove(k->exited);
	close(k->pidfd);
	wl_list_remove(&k->link);
	free(k);
}

static int handle_kill_timer(void *data) {
	struct pending_kill *k = data;
	alog("pid %d ignored SIGTERM; sending SIGKILL", (int)k->pid);
	syscall(SYS_pidfd_send_signal, k->pidfd, SIGKILL, NULL, 0);
	pending_kill_free(k);
	return 0;
}

static int handle_kill_exited(int fd, uint32_t mask, void *data) {
	pending_kill_free(data);
	return 0;
}

static pid_t view_pid(struct akasha_view *view) {
	pid_t pid = 0;
	switch (view->type) {
	case VIEW_XDG:
		wl_client_get_credentials(wl_resource_get_client(view->xdg_toplevel->resource),
			&pid, NULL, NULL);
		break;
#ifdef XWAYLAND
	case VIEW_XWAYLAND:
		pid = view->xsurface->pid;
		break;
#endif
	}
	return pid;
}

static void view_kill(struct akasha_server *server, struct akasha_view *view) {
	pid_t pid = view_pid(view);
	if (pid <= 1 || pid == getpid() || pid == server->overlay_pid) {
#ifdef XWAYLAND
		/* X11 apps that hide their pid: cut their X connection instead */
		xcb_connection_t *xcb = view->type == VIEW_XWAYLAND && server->xwayland ?
			wlr_xwayland_get_xwm_connection(server->xwayland) : NULL;
		if (xcb) {
			alog("kill! %s: no pid, closing its X connection", view->name);
			xcb_kill_client(xcb, view->xsurface->window_id);
			xcb_flush(xcb);
			return;
		}
#endif
		alog("kill! %s: no pid to kill", view->name);
		return;
	}
	int pidfd = syscall(SYS_pidfd_open, pid, 0);
	if (pidfd < 0) {
		alog("kill! %s: pid %d: %s", view->name, (int)pid, strerror(errno));
		return;
	}
	alog("kill! %s: SIGTERM to pid %d", view->name, (int)pid);
	if (syscall(SYS_pidfd_send_signal, pidfd, SIGTERM, NULL, 0) < 0) {
		close(pidfd);
		return;
	}
	struct wl_event_loop *loop = wl_display_get_event_loop(server->wl_display);
	struct pending_kill *k = calloc(1, sizeof(*k));
	k->server = server;
	k->pidfd = pidfd;
	k->pid = pid;
	k->timer = wl_event_loop_add_timer(loop, handle_kill_timer, k);
	k->exited = wl_event_loop_add_fd(loop, pidfd, WL_EVENT_READABLE, handle_kill_exited, k);
	wl_event_source_timer_update(k->timer, KILL_GRACE_MS);
	wl_list_insert(&server->kills, &k->link);
}

/* arg: a buffer name, or the focused window */
void buffer_kill_force(struct akasha_server *server, const Arg *arg) {
	struct akasha_view *view = arg && arg->s ? buffer_by_name(server, arg->s) : server->focused;
	if (view) {
		view_kill(server, view);
	}
}

void kills_finish(struct akasha_server *server) {
	struct pending_kill *k, *tmp;
	wl_list_for_each_safe(k, tmp, &server->kills, link) {
		pending_kill_free(k);
	}
}

/* covers the whole output, bars too; leaving the buffer ends it */
void buffer_fullscreen(struct akasha_server *server, const Arg *arg) {
	struct akasha_view *view = buffer_current(server);
	if (view) {
		view_request_fullscreen(view, !view->fullscreen);
	}
}

void buffer_list_log(struct akasha_server *server, const Arg *arg) {
	alog("buffers (most recent first):");
	struct akasha_view *view;
	int i = 0;
	wl_list_for_each(view, &server->buffers, link) {
		alog("  %d  %s%s", i, view->name, i == 0 ? "  (current)" : "");
		i++;
	}
	if (i == 0) {
		alog("  (none)");
	}
}

void quit(struct akasha_server *server, const Arg *arg) {
	wl_display_terminate(server->wl_display);
}

static const struct action actions[] = {
	{ "spawn", spawn },
	{ "next", buffer_next },
	{ "prev", buffer_prev },
	{ "toggle", buffer_toggle },
	{ "kill", buffer_kill },
	{ "kill!", buffer_kill_force },
	{ "fullscreen", buffer_fullscreen },
	{ "overlay", overlay_toggle },
	{ "quit", quit },
	{ "split-right", split_right },
	{ "split-below", split_below },
	{ "pane-close", pane_close },
	{ "pane-only", pane_only },
	{ "pane-next", pane_next },
	{ "pane-swap", pane_swap },
	{ "pane-grow", pane_grow },
	{ "pane-shrink", pane_shrink },
	{ "focus-left", focus_left },
	{ "focus-down", focus_down },
	{ "focus-up", focus_up },
	{ "focus-right", focus_right },
	{ "reload", reload },
	{ "power", output_power },
};

const struct action *action_list(size_t *n) {
	*n = LENGTH(actions);
	return actions;
}

static uint32_t binding_mods(struct akasha_server *server, uint32_t mods) {
	return (mods & MOD) ? (mods & ~MOD) | server->modkey : mods;
}

/* "Super+Shift+X" */
static size_t combo_describe(uint32_t mods, xkb_keysym_t sym, char *buf, size_t size) {
	static const struct { uint32_t mod; const char *name; } names[] = {
		{ WLR_MODIFIER_LOGO, "Super" }, { WLR_MODIFIER_CTRL, "Ctrl" },
		{ WLR_MODIFIER_ALT, "Alt" }, { WLR_MODIFIER_SHIFT, "Shift" },
	};
	size_t len = 0;
	buf[0] = '\0';
	for (size_t i = 0; i < LENGTH(names); i++) {
		if (mods & names[i].mod && len < size) {
			len += snprintf(buf + len, size - len, "%s+", names[i].name);
		}
	}
	if (len < size) {
		char sym_name[64];
		xkb_keysym_get_name(sym, sym_name, sizeof(sym_name));
		len += snprintf(buf + len, size - len, "%s", sym_name);
	}
	return len < size ? len : size - 1;
}

/* The keys that run func, comma separated ("" if none); later bindings hide earlier ones */
void action_keys(struct akasha_server *server,
		void (*func)(struct akasha_server *, const Arg *), char *buf, size_t size) {
	struct akasha_config *c = &server->config;
	size_t len = 0;
	buf[0] = '\0';
	for (size_t i = 0; i < c->n_bindings; i++) {
		struct binding *b = &c->bindings[i];
		if (b->func != func) {
			continue;
		}
		bool hidden = false;
		for (size_t j = i + 1; j < c->n_bindings && !hidden; j++) {
			hidden = c->bindings[j].keysym == b->keysym &&
				binding_mods(server, c->bindings[j].mods) == binding_mods(server, b->mods);
		}
		if (hidden || len + 2 >= size) {
			continue;
		}
		if (len > 0) {
			len += snprintf(buf + len, size - len, ", ");
			if (len >= size) {
				buf[size - 1] = '\0';
				break;
			}
		}
		len += combo_describe(binding_mods(server, b->mods), b->keysym, buf + len, size - len);
	}
}

const struct action *action_find(const char *name) {
	for (size_t i = 0; i < LENGTH(actions); i++) {
		if (strcmp(actions[i].name, name) == 0) {
			return &actions[i];
		}
	}
	return NULL;
}

void reload(struct akasha_server *server, const Arg *arg) {
	config_load(server);
	wlr_scene_rect_set_color(server->bg, server->config.bgcolor);
	for (size_t i = 0; i < LENGTH(server->border); i++) {
		wlr_scene_rect_set_color(server->border[i], server->config.border_color);
	}
	input_apply_config(server);
	cursor_theme_apply(server);
	struct akasha_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		output_configure(output);
	}
	output_manager_update(server);
	refocus(server);
	alog("configuration reloaded");
}

/* arg "commands": M-x, run an action by name */
void overlay_toggle(struct akasha_server *server, const Arg *arg) {
	const char *f[] = { "overlay", arg && arg->s ? arg->s : NULL };
	ipc_event(server, f, f[1] ? 2 : 1);
}
