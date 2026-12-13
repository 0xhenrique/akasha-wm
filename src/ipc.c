#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include "akasha.h"

#define IPC_LINE_MAX 4096
#define IPC_OUT_MAX (1 << 20)

struct ipc_client {
	struct wl_list link;
	struct akasha_server *server;
	int fd;
	struct wl_event_source *source;
	char in[IPC_LINE_MAX];
	size_t in_len;
	char *out;
	size_t out_len, out_cap;
	bool subscribed;
	pid_t pid; /* of the peer, from SO_PEERCRED; 0 unknown */
	bool dead;
};

static void client_destroy(struct ipc_client *client) {
	wl_event_source_remove(client->source);
	close(client->fd);
	wl_list_remove(&client->link);
	free(client->out);
	free(client);
}

static void client_update_mask(struct ipc_client *client) {
	uint32_t mask = WL_EVENT_READABLE;
	if (client->out_len > 0) {
		mask |= WL_EVENT_WRITABLE;
	}
	wl_event_source_fd_update(client->source, mask);
}

static void client_flush(struct ipc_client *client) {
	while (client->out_len > 0 && !client->dead) {
		ssize_t n = send(client->fd, client->out, client->out_len, MSG_NOSIGNAL);
		if (n < 0) {
			if (errno == EAGAIN || errno == EINTR) {
				break;
			}
			client->dead = true;
			return;
		}
		memmove(client->out, client->out + n, client->out_len - n);
		client->out_len -= n;
	}
	if (!client->dead) {
		client_update_mask(client);
	}
}

static bool client_reap(struct ipc_client *client) {
	if (client->dead && client != client->server->ipc_busy) {
		client_destroy(client);
		return true;
	}
	return false;
}

static bool client_queue(struct ipc_client *client, const char *data, size_t len) {
	if (client->dead) {
		return false;
	}
	if (client->out_len + len > IPC_OUT_MAX) {
		/* a subscriber that stopped reading */
		client->dead = true;
		return false;
	}
	if (client->out_len + len > client->out_cap) {
		size_t cap = client->out_cap ? client->out_cap : 256;
		while (cap < client->out_len + len) {
			cap *= 2;
		}
		char *out = realloc(client->out, cap);
		if (!out) {
			client->dead = true;
			return false;
		}
		client->out = out;
		client->out_cap = cap;
	}
	memcpy(client->out + client->out_len, data, len);
	client->out_len += len;
	return true;
}

static bool client_send(struct ipc_client *client, const char *const *fields, size_t n) {
	char line[IPC_LINE_MAX];
	size_t len = 0;
	for (size_t i = 0; i < n && len < sizeof(line) - 1; i++) {
		if (i > 0) {
			line[len++] = '\t';
		}
		for (const char *p = fields[i] ? fields[i] : ""; *p && len < sizeof(line) - 1; p++) {
			line[len++] = (*p == '\t' || *p == '\n') ? ' ' : *p;
		}
	}
	line[len++] = '\n';
	return client_queue(client, line, len);
}

static void send_fields(void *client, const char *const *fields, size_t n) {
	client_send(client, fields, n);
}

static bool reply_ok(struct ipc_client *client) {
	const char *f[] = { "ok" };
	return client_send(client, f, 1);
}

static bool reply_error(struct ipc_client *client, const char *msg) {
	const char *f[] = { "error", msg };
	return client_send(client, f, 2);
}

static void handle_command(struct ipc_client *client, char *line) {
	struct akasha_server *server = client->server;
	char *arg = strchr(line, ' ');
	if (arg) {
		*arg++ = '\0';
		while (*arg == ' ') {
			arg++;
		}
		if (*arg == '\0') {
			arg = NULL;
		}
	}

	if (strcmp(line, "list") == 0) {
		struct akasha_view *view;
		struct akasha_view *current = buffer_current(server);
		wl_list_for_each(view, &server->buffers, link) {
			const char *title = view_title(view);
			const char *app_id = view_app_id(view);
			const char *f[] = { view->name,
				view == current ? "current" : view->pane ? "visible" :
				view->is_new ? "new" : "hidden",
				title ? title : "", app_id ? app_id : "", toplevel_identifier(view) };
			client_send(client, f, 5);
		}
		reply_ok(client);
		return;
	}
	if (strcmp(line, "actions") == 0) {
		/* name<TAB>keys, for M-x */
		size_t n;
		const struct action *list = action_list(&n);
		for (size_t i = 0; i < n; i++) {
			char keys[512];
			action_keys(server, list[i].func, keys, sizeof(keys));
			const char *f[] = { list[i].name, keys };
			client_send(client, f, 2);
		}
		reply_ok(client);
		return;
	}
	if (strcmp(line, "status-slots") == 0) {
		/* left|right<TAB>name<TAB>arg, exec: left|right<TAB>exec<TAB>ms<TAB>command */
		for (size_t i = 0; i < server->config.n_status; i++) {
			const struct status_slot *s = &server->config.status[i];
			char ms[16];
			snprintf(ms, sizeof(ms), "%d", s->interval_ms);
			bool exec = strcmp(s->name, "exec") == 0;
			const char *f[] = { s->right ? "right" : "left", s->name, exec ? ms : s->arg, s->arg };
			client_send(client, f, exec ? 4 : 3);
		}
		reply_ok(client);
		return;
	}
	if (strcmp(line, "config-errors") == 0) {
		/* the config's bad lines; "rejected" first when a reload kept the old settings */
		if (server->config_rejected) {
			const char *f[] = { "rejected" };
			client_send(client, f, 1);
		}
		for (size_t i = 0; i < server->n_config_errors; i++) {
			const char *f[] = { server->config_errors[i] };
			client_send(client, f, 1);
		}
		reply_ok(client);
		return;
	}
	if (strcmp(line, "wallpaper") == 0) {
		/* image or none, mode, pid of swaybg (0: not running), behind-overlay
		 * on|off, the output it's shown behind the overlay on (- if none) and
		 * how many background surfaces are raised there, and whether an
		 * overlay opening now shows a wallpaper behind it (for its colour) */
		char pid[16], raised[16];
		snprintf(pid, sizeof(pid), "%d", (int)wallpaper_pid(server));
		int n;
		const char *on = layers_backdrop(server, &n);
		snprintf(raised, sizeof(raised), "%d", n);
		const struct akasha_config *c = &server->config;
		const char *f[] = { c->wallpaper ? c->wallpaper : "none", c->wallpaper_mode, pid,
			c->wallpaper_behind_overlay ? "on" : "off", on ? on : "-", raised,
			layers_backdrop_next(server) ? "yes" : "no" };
		client_send(client, f, LENGTH(f));
		reply_ok(client);
		return;
	}
	if (strcmp(line, "overlay-theme") == 0) {
		/* key<TAB>value from the config's overlay lines, in order */
		for (size_t i = 0; i < server->config.n_overlay_theme; i++) {
			char entry[IPC_LINE_MAX];
			snprintf(entry, sizeof(entry), "%s", server->config.overlay_theme[i]);
			size_t key_len = strcspn(entry, "\t");
			const char *f[] = { entry, entry[key_len] ? entry + key_len + 1 : "" };
			entry[key_len] = '\0';
			client_send(client, f, 2);
		}
		reply_ok(client);
		return;
	}
	if (strcmp(line, "shelf-budget") == 0) {
		char mb[16];
		snprintf(mb, sizeof(mb), "%d", server->config.shelf_budget_mb);
		const char *f[] = { mb };
		client_send(client, f, 1);
		reply_ok(client);
		return;
	}
	if (strcmp(line, "fades") == 0) {
		fade_list(server, send_fields, client);
		reply_ok(client);
		return;
	}
	if (strcmp(line, "layers") == 0) {
		layers_list(server, send_fields, client);
		reply_ok(client);
		return;
	}
	if (strcmp(line, "switch") == 0) {
		struct akasha_view *view = arg ? buffer_by_name(server, arg) : NULL;
		if (!view) {
			reply_error(client, "no such buffer");
			return;
		}
		user_activity(server);
		buffer_show(view);
		reply_ok(client);
		return;
	}
	if (strcmp(line, "close") == 0) {
		struct akasha_view *view = arg ? buffer_by_name(server, arg) : server->focused;
		if (!view) {
			reply_error(client, arg ? "no such buffer" : "nothing focused");
			return;
		}
		view_close(view);
		reply_ok(client);
		return;
	}
	if (strcmp(line, "spawn") == 0) {
		if (!arg) {
			reply_error(client, "missing command");
			return;
		}
		Arg a = { .s = arg };
		spawn(server, &a);
		reply_ok(client);
		return;
	}
	if (strcmp(line, "rename") == 0) {
		/* "rename NEW" for the focused buffer, "rename OLD<TAB>NEW" for another */
		char *tab = arg ? strchr(arg, '\t') : NULL;
		struct akasha_view *view;
		if (tab) {
			*tab = '\0';
			view = buffer_by_name(server, arg);
		} else {
			view = buffer_current(server);
		}
		if (!view) {
			reply_error(client, tab ? "no such buffer" : "no current buffer");
			return;
		}
		const char *err = buffer_rename(view, tab ? tab + 1 : (arg ? arg : ""));
		if (err) {
			reply_error(client, err);
			return;
		}
		reply_ok(client);
		return;
	}
	if (strcmp(line, "headless-add") == 0 || strcmp(line, "headless-remove") == 0) {
		const char *err = !arg ? "missing output name" : line[9] == 'a' ?
			output_headless_add(server, arg) : output_headless_remove(server, arg);
		if (err) {
			reply_error(client, err);
			return;
		}
		reply_ok(client);
		return;
	}
	if (strcmp(line, "pong") == 0) {
		overlay_pong(server, arg ? arg : "");
		reply_ok(client);
		return;
	}
	if (strcmp(line, "subscribe") == 0) {
		client->subscribed = true;
		reply_ok(client);
		return;
	}

	const struct action *action = action_find(line);
	if (!action) {
		reply_error(client, "unknown command");
		return;
	}
	Arg a = { .s = arg };
	/* the user moving around, not a launch or an idle daemon */
	if (action->func != spawn && action->func != output_power && action->func != reload) {
		user_activity(server);
	}
	server->action_error[0] = '\0';
	action->func(server, &a);
	if (server->action_error[0]) {
		reply_error(client, server->action_error);
		return;
	}
	reply_ok(client);
}

static void client_read(struct ipc_client *client) {
	ssize_t n = read(client->fd, client->in + client->in_len,
		sizeof(client->in) - client->in_len);
	if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
		client->dead = true;
		return;
	}
	if (n < 0) {
		return;
	}
	client->in_len += n;

	char *start = client->in;
	char *nl;
	while (!client->dead &&
			(nl = memchr(start, '\n', client->in + client->in_len - start))) {
		*nl = '\0';
		if (nl > start && nl[-1] == '\r') {
			nl[-1] = '\0';
		}
		if (*start) {
			handle_command(client, start);
		}
		start = nl + 1;
	}
	client->in_len -= start - client->in;
	memmove(client->in, start, client->in_len);
	if (client->in_len == sizeof(client->in)) {
		reply_error(client, "line too long");
		client_flush(client);
		client->dead = true;
	}
}

static int handle_client_event(int fd, uint32_t mask, void *data) {
	struct ipc_client *client = data;
	struct akasha_server *server = client->server;

	server->ipc_busy = client;
	if (mask & (WL_EVENT_ERROR | WL_EVENT_HANGUP)) {
		client->dead = true;
	}
	if (!client->dead && (mask & WL_EVENT_READABLE)) {
		client_read(client);
	}
	client_flush(client);
	server->ipc_busy = NULL;
	client_reap(client);
	return 0;
}

static int handle_accept(int fd, uint32_t mask, void *data) {
	struct akasha_server *server = data;
	int cfd = accept4(fd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
	if (cfd < 0) {
		return 0;
	}
	struct ipc_client *client = calloc(1, sizeof(*client));
	if (!client) {
		close(cfd);
		return 0;
	}
	client->server = server;
	client->fd = cfd;
	struct ucred cred;
	socklen_t len = sizeof(cred);
	if (getsockopt(cfd, SOL_SOCKET, SO_PEERCRED, &cred, &len) == 0) {
		client->pid = cred.pid;
	}
	client->source = wl_event_loop_add_fd(wl_display_get_event_loop(server->wl_display),
		cfd, WL_EVENT_READABLE, handle_client_event, client);
	wl_list_insert(&server->ipc_clients, &client->link);
	return 0;
}

void ipc_event(struct akasha_server *server, const char *const *fields, size_t n) {
	struct ipc_client *client, *tmp;
	wl_list_for_each_safe(client, tmp, &server->ipc_clients, link) {
		if (client->subscribed && !client->dead) {
			client_send(client, fields, n);
			client_flush(client);
			client_reap(client);
		}
	}
}

/* An event for the subscribers of one process only (the overlay's pings) */
bool ipc_event_to(struct akasha_server *server, pid_t pid, const char *const *fields, size_t n) {
	bool sent = false;
	struct ipc_client *client, *tmp;
	wl_list_for_each_safe(client, tmp, &server->ipc_clients, link) {
		if (client->subscribed && !client->dead && client->pid == pid) {
			sent = true;
			client_send(client, fields, n);
			client_flush(client);
			client_reap(client);
		}
	}
	return sent;
}

bool ipc_init(struct akasha_server *server, const char *wayland_display) {
	wl_list_init(&server->ipc_clients);
	server->ipc_fd = -1;

	const char *dir = getenv("XDG_RUNTIME_DIR");
	if (!dir) {
		alog("XDG_RUNTIME_DIR not set; IPC disabled");
		return false;
	}
	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	int len = snprintf(addr.sun_path, sizeof(addr.sun_path), "%s/akasha-%s.sock",
		dir, wayland_display);
	if (len < 0 || (size_t)len >= sizeof(addr.sun_path)) {
		alog("IPC socket path too long; IPC disabled");
		return false;
	}

	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0) {
		alog("IPC socket: %s", strerror(errno));
		return false;
	}

	unlink(addr.sun_path);
	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(fd, 8) < 0) {
		alog("IPC bind %s: %s", addr.sun_path, strerror(errno));
		close(fd);
		return false;
	}

	server->ipc_fd = fd;
	memcpy(server->ipc_path, addr.sun_path, sizeof(addr.sun_path));
	server->ipc_source = wl_event_loop_add_fd(wl_display_get_event_loop(server->wl_display),
		fd, WL_EVENT_READABLE, handle_accept, server);
	setenv("AKASHA_SOCKET", server->ipc_path, true);
	return true;
}

void ipc_finish(struct akasha_server *server) {
	struct ipc_client *client, *tmp;
	wl_list_for_each_safe(client, tmp, &server->ipc_clients, link) {
		client_destroy(client);
	}
	if (server->ipc_fd >= 0) {
		wl_event_source_remove(server->ipc_source);
		close(server->ipc_fd);
		unlink(server->ipc_path);
	}
}
