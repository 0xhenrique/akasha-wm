/*
 * akasha-test-taskbar: what a bar (waybar, polybar...) sees through
 * wlr-foreign-toplevel-management.
 *   (no args)          one line per window: APP_ID<TAB>TITLE<TAB>STATES<TAB>OUTPUTS
 *                      (states: activated, fullscreen, comma-separated; - for none)
 *   activate APP_ID    asks for that window to be shown and focused
 *   close APP_ID       asks for it to close
 *   fullscreen APP_ID  / unfullscreen APP_ID
 */
#define _GNU_SOURCE
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-client.h>
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"

#define MAX_WINDOWS 64
#define MAX_OUTPUTS 8

static struct wl_seat *seat;
static struct zwlr_foreign_toplevel_manager_v1 *manager;
static struct { struct wl_output *output; char name[64]; } outputs[MAX_OUTPUTS];
static int n_outputs;

struct window {
	struct zwlr_foreign_toplevel_handle_v1 *handle;
	char app_id[256], title[256], states[64], on[256];
	bool closed;
};
static struct window windows[MAX_WINDOWS];
static int n_windows;

static void output_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw,
		int32_t ph, int32_t subpixel, const char *make, const char *model, int32_t transform) {
}
static void output_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w, int32_t h,
		int32_t refresh) {
}
static void output_done(void *d, struct wl_output *o) {
}
static void output_scale(void *d, struct wl_output *o, int32_t factor) {
}
static void output_name(void *d, struct wl_output *o, const char *name) {
	for (int i = 0; i < n_outputs; i++) {
		if (outputs[i].output == o) {
			snprintf(outputs[i].name, sizeof(outputs[i].name), "%s", name);
		}
	}
}
static void output_description(void *d, struct wl_output *o, const char *desc) {
}
static const struct wl_output_listener output_listener = {
	output_geometry, output_mode, output_done, output_scale, output_name, output_description,
};

static void handle_title(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, const char *title) {
	struct window *w = d;
	snprintf(w->title, sizeof(w->title), "%s", title);
}
static void handle_app_id(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, const char *id) {
	struct window *w = d;
	snprintf(w->app_id, sizeof(w->app_id), "%s", id);
}
static void handle_output_enter(void *d, struct zwlr_foreign_toplevel_handle_v1 *h,
		struct wl_output *o) {
	struct window *w = d;
	for (int i = 0; i < n_outputs; i++) {
		if (outputs[i].output == o) {
			size_t len = strlen(w->on);
			snprintf(w->on + len, sizeof(w->on) - len, "%s%s", len ? "," : "", outputs[i].name);
		}
	}
}
static void handle_output_leave(void *d, struct zwlr_foreign_toplevel_handle_v1 *h,
		struct wl_output *o) {
	struct window *w = d;
	w->on[0] = '\0'; /* tests use one output */
}
static void handle_state(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_array *state) {
	struct window *w = d;
	w->states[0] = '\0';
	uint32_t *s;
	wl_array_for_each(s, state) {
		const char *name = *s == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED ? "activated" :
			*s == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_FULLSCREEN ? "fullscreen" :
			*s == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MAXIMIZED ? "maximized" : "minimized";
		size_t len = strlen(w->states);
		snprintf(w->states + len, sizeof(w->states) - len, "%s%s", len ? "," : "", name);
	}
}
static void handle_done(void *d, struct zwlr_foreign_toplevel_handle_v1 *h) {
}
static void handle_closed(void *d, struct zwlr_foreign_toplevel_handle_v1 *h) {
	struct window *w = d;
	w->closed = true;
}
static void handle_parent(void *d, struct zwlr_foreign_toplevel_handle_v1 *h,
		struct zwlr_foreign_toplevel_handle_v1 *parent) {
}
static const struct zwlr_foreign_toplevel_handle_v1_listener handle_listener = {
	handle_title, handle_app_id, handle_output_enter, handle_output_leave, handle_state,
	handle_done, handle_closed, handle_parent,
};

static void manager_toplevel(void *d, struct zwlr_foreign_toplevel_manager_v1 *m,
		struct zwlr_foreign_toplevel_handle_v1 *h) {
	if (n_windows == MAX_WINDOWS) {
		return;
	}
	struct window *w = &windows[n_windows++];
	w->handle = h;
	zwlr_foreign_toplevel_handle_v1_add_listener(h, &handle_listener, w);
}
static void manager_finished(void *d, struct zwlr_foreign_toplevel_manager_v1 *m) {
}
static const struct zwlr_foreign_toplevel_manager_v1_listener manager_listener = {
	manager_toplevel, manager_finished,
};

static void global(void *d, struct wl_registry *r, uint32_t name, const char *iface,
		uint32_t version) {
	if (strcmp(iface, wl_seat_interface.name) == 0 && !seat) {
		seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
	} else if (strcmp(iface, wl_output_interface.name) == 0 && n_outputs < MAX_OUTPUTS &&
			version >= 4) {
		outputs[n_outputs].output = wl_registry_bind(r, name, &wl_output_interface, 4);
		wl_output_add_listener(outputs[n_outputs].output, &output_listener, NULL);
		n_outputs++;
	} else if (strcmp(iface, zwlr_foreign_toplevel_manager_v1_interface.name) == 0) {
		manager = wl_registry_bind(r, name, &zwlr_foreign_toplevel_manager_v1_interface,
			version < 3 ? version : 3);
	}
}
static void global_remove(void *d, struct wl_registry *r, uint32_t name) {
}
static const struct wl_registry_listener registry_listener = { global, global_remove };

int main(int argc, char *argv[]) {
	const char *cmd = argc > 1 ? argv[1] : NULL;
	if (cmd && argc < 3) {
		fprintf(stderr, "usage: taskbar [activate|close|fullscreen|unfullscreen APP_ID]\n");
		return 2;
	}
	struct wl_display *display = wl_display_connect(NULL);
	if (!display) {
		return 1;
	}
	wl_registry_add_listener(wl_display_get_registry(display), &registry_listener, NULL);
	wl_display_roundtrip(display);
	if (!manager) {
		fprintf(stderr, "taskbar: no wlr-foreign-toplevel-management\n");
		return 1;
	}
	zwlr_foreign_toplevel_manager_v1_add_listener(manager, &manager_listener, NULL);
	wl_display_roundtrip(display);
	wl_display_roundtrip(display);

	if (!cmd) {
		for (int i = 0; i < n_windows; i++) {
			struct window *w = &windows[i];
			if (!w->closed) {
				printf("%s\t%s\t%s\t%s\n", w->app_id, w->title, w->states[0] ? w->states : "-",
					w->on[0] ? w->on : "-");
			}
		}
		return 0;
	}
	struct window *target = NULL;
	for (int i = 0; i < n_windows; i++) {
		if (!windows[i].closed && strcmp(windows[i].app_id, argv[2]) == 0) {
			target = &windows[i];
		}
	}
	if (!target) {
		fprintf(stderr, "taskbar: no window %s\n", argv[2]);
		return 1;
	}
	if (strcmp(cmd, "activate") == 0) {
		zwlr_foreign_toplevel_handle_v1_activate(target->handle, seat);
	} else if (strcmp(cmd, "close") == 0) {
		zwlr_foreign_toplevel_handle_v1_close(target->handle);
	} else if (strcmp(cmd, "fullscreen") == 0) {
		zwlr_foreign_toplevel_handle_v1_set_fullscreen(target->handle, NULL);
	} else if (strcmp(cmd, "unfullscreen") == 0) {
		zwlr_foreign_toplevel_handle_v1_unset_fullscreen(target->handle);
	} else {
		fprintf(stderr, "taskbar: unknown command %s\n", cmd);
		return 2;
	}
	wl_display_roundtrip(display);
	return 0;
}
