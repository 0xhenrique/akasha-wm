#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wlr/util/log.h>
#include "akasha.h"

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

void buffer_kill(struct akasha_server *server, const Arg *arg) {
	if (server->focused) {
		view_close(server->focused);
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
	struct akasha_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		output_configure(output);
	}
	output_manager_update(server);
	refocus(server);
	alog("configuration reloaded");
}

void overlay_toggle(struct akasha_server *server, const Arg *arg) {
	const char *f[] = { "overlay" };
	ipc_event(server, f, 1);
}
