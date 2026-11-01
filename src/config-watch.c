/*
 * Hot reload: inotify on the config's directory (editors write a new file
 * and rename it over the old one, so watching the file itself would lose
 * it), debounced, and only when the content changed. With no directory yet,
 * its parent is watched until it appears.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <string.h>
#include <sys/inotify.h>
#include <unistd.h>
#include "akasha.h"

#define DEBOUNCE_MS 200

static void watch_dir(struct akasha_server *server) {
	char dir[4096];
	if (!config_dir(dir, sizeof(dir))) {
		return;
	}
	server->config_wd = inotify_add_watch(server->config_inotify, dir,
		IN_CLOSE_WRITE | IN_MOVED_TO | IN_MOVED_FROM | IN_CREATE | IN_DELETE |
		IN_DELETE_SELF | IN_MOVE_SELF);
	if (server->config_wd >= 0) {
		if (server->config_parent_wd >= 0) {
			inotify_rm_watch(server->config_inotify, server->config_parent_wd);
			server->config_parent_wd = -1;
		}
		return;
	}
	/* no directory yet: wait for it in its parent */
	char *slash = strrchr(dir, '/');
	if (!slash || server->config_parent_wd >= 0) {
		return;
	}
	*slash = '\0';
	server->config_parent_wd = inotify_add_watch(server->config_inotify, dir,
		IN_CREATE | IN_MOVED_TO);
	if (server->config_parent_wd < 0) {
		alog("cannot watch %s for the config: %s", dir, strerror(errno));
	}
}

static int handle_debounce(void *data) {
	struct akasha_server *server = data;
	if (config_file_hash() == server->config_hash) {
		return 0;
	}
	alog("config changed, reloading");
	reload(server, NULL);
	return 0;
}

static int handle_inotify(int fd, uint32_t mask, void *data) {
	struct akasha_server *server = data;
	char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	bool changed = false, rewatch = false;
	ssize_t len;
	while ((len = read(fd, buf, sizeof(buf))) > 0) {
		for (char *p = buf; p < buf + len;) {
			struct inotify_event *ev = (struct inotify_event *)p;
			p += sizeof(*ev) + ev->len;
			if (ev->wd == server->config_parent_wd) {
				rewatch = rewatch || (ev->len && strcmp(ev->name, "akasha") == 0);
			} else if (ev->wd == server->config_wd) {
				if (ev->mask & (IN_DELETE_SELF | IN_MOVE_SELF | IN_IGNORED)) {
					/* the directory went: wait for a new one */
					inotify_rm_watch(fd, server->config_wd);
					server->config_wd = -1;
					rewatch = changed = true;
				} else if (ev->len && strcmp(ev->name, "config") == 0) {
					changed = true;
				}
			}
		}
	}
	if (rewatch) {
		watch_dir(server);
		/* a directory that came with its config already in it */
		changed = true;
	}
	if (changed) {
		wl_event_source_timer_update(server->config_debounce, DEBOUNCE_MS);
	}
	return 0;
}

void config_watch_init(struct akasha_server *server) {
	server->config_wd = server->config_parent_wd = -1;
	server->config_inotify = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (server->config_inotify < 0) {
		alog("no hot reload: inotify: %s", strerror(errno));
		return;
	}
	struct wl_event_loop *loop = wl_display_get_event_loop(server->wl_display);
	server->config_inotify_source = wl_event_loop_add_fd(loop, server->config_inotify,
		WL_EVENT_READABLE, handle_inotify, server);
	server->config_debounce = wl_event_loop_add_timer(loop, handle_debounce, server);
	watch_dir(server);
}

void config_watch_finish(struct akasha_server *server) {
	if (server->config_debounce) {
		wl_event_source_remove(server->config_debounce);
		server->config_debounce = NULL;
	}
	if (server->config_inotify_source) {
		wl_event_source_remove(server->config_inotify_source);
		server->config_inotify_source = NULL;
	}
	if (server->config_inotify >= 0) {
		close(server->config_inotify);
		server->config_inotify = -1;
	}
}
