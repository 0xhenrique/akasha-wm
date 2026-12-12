/* ext-foreign-toplevel-list (windows for portals and newer taskbars),
 * wlr-foreign-toplevel-management (the windows for waybar, polybar, tint2...:
 * listed, focused and closed from the bar), and
 * capturing one window (ext-image-copy-capture with a toplevel source): what
 * window sharing in xdg-desktop-portal-wlr uses. */
#include <string.h>
#include <wlr/types/wlr_ext_foreign_toplevel_list_v1.h>
#include <wlr/types/wlr_foreign_toplevel_management_v1.h>
#include <wlr/types/wlr_ext_image_capture_source_v1.h>
#include <wlr/types/wlr_scene.h>
#include "akasha.h"

static bool listed(struct akasha_view *view) {
#ifdef XWAYLAND
	if (view->type == VIEW_XWAYLAND && view->unmanaged) {
		return false; /* menus, tooltips */
	}
#endif
	return true;
}

static struct wlr_ext_foreign_toplevel_handle_v1_state state_of(struct akasha_view *view) {
	return (struct wlr_ext_foreign_toplevel_handle_v1_state){
		.title = view_title(view),
		.app_id = view_app_id(view),
	};
}

/* A bar clicking a window: shown like any switch (dialogs on top of theirs) */
static void handle_wlr_activate(struct wl_listener *listener, void *data) {
	struct akasha_view *view = wl_container_of(listener, view, wlr_toplevel_activate);
	if (!view->server->locked) {
		view_activate(view);
	}
}

static void handle_wlr_close(struct wl_listener *listener, void *data) {
	struct akasha_view *view = wl_container_of(listener, view, wlr_toplevel_close);
	view_close(view);
}

static void handle_wlr_fullscreen(struct wl_listener *listener, void *data) {
	struct akasha_view *view = wl_container_of(listener, view, wlr_toplevel_fullscreen);
	struct wlr_foreign_toplevel_handle_v1_fullscreen_event *event = data;
	if (!view->is_dialog) {
		view_request_fullscreen(view, event->fullscreen);
	}
}

/* Title and app id for the bars, sent only when they changed */
static void wlr_toplevel_names(struct akasha_view *view) {
	const char *title = view_title(view), *app_id = view_app_id(view);
	title = title ? title : "";
	app_id = app_id ? app_id : "";
	if (!view->wlr_toplevel->title || strcmp(view->wlr_toplevel->title, title) != 0) {
		wlr_foreign_toplevel_handle_v1_set_title(view->wlr_toplevel, title);
	}
	if (!view->wlr_toplevel->app_id || strcmp(view->wlr_toplevel->app_id, app_id) != 0) {
		wlr_foreign_toplevel_handle_v1_set_app_id(view->wlr_toplevel, app_id);
	}
}

static void wlr_toplevel_add(struct akasha_view *view) {
	view->wlr_toplevel = wlr_foreign_toplevel_handle_v1_create(view->server->wlr_toplevels);
	if (!view->wlr_toplevel) {
		return;
	}
	wlr_toplevel_names(view);
	/* focused before it was listed (mapping focuses it) */
	wlr_foreign_toplevel_handle_v1_set_activated(view->wlr_toplevel, view->server->focused == view);
	view->wlr_toplevel_activate.notify = handle_wlr_activate;
	wl_signal_add(&view->wlr_toplevel->events.request_activate, &view->wlr_toplevel_activate);
	view->wlr_toplevel_close.notify = handle_wlr_close;
	wl_signal_add(&view->wlr_toplevel->events.request_close, &view->wlr_toplevel_close);
	view->wlr_toplevel_fullscreen.notify = handle_wlr_fullscreen;
	wl_signal_add(&view->wlr_toplevel->events.request_fullscreen,
		&view->wlr_toplevel_fullscreen);
	toplevels_sync(view->server);
}

static void wlr_toplevel_remove(struct akasha_view *view) {
	if (view->wlr_toplevel) {
		wl_list_remove(&view->wlr_toplevel_activate.link);
		wl_list_remove(&view->wlr_toplevel_close.link);
		wl_list_remove(&view->wlr_toplevel_fullscreen.link);
		wlr_foreign_toplevel_handle_v1_destroy(view->wlr_toplevel);
		view->wlr_toplevel = NULL;
	}
}

void toplevel_set_activated(struct akasha_view *view, bool activated) {
	if (view->wlr_toplevel) {
		wlr_foreign_toplevel_handle_v1_set_activated(view->wlr_toplevel, activated);
	}
}

/* Which output each window is on (a pane showing it there; a dialog goes
 * with its buffer; a hidden buffer is on none) and whether it's fullscreen */
static void wlr_toplevel_place(struct akasha_view *view) {
	struct akasha_view *buffer = view_root(view);
	struct wlr_output *on = buffer->pane && buffer->pane->output ?
		buffer->pane->output->wlr_output : NULL;
	struct wlr_foreign_toplevel_handle_v1_output *entry, *tmp;
	bool there = false;
	wl_list_for_each_safe(entry, tmp, &view->wlr_toplevel->outputs, link) {
		if (entry->output == on) {
			there = true;
		} else {
			wlr_foreign_toplevel_handle_v1_output_leave(view->wlr_toplevel, entry->output);
		}
	}
	if (on && !there) {
		wlr_foreign_toplevel_handle_v1_output_enter(view->wlr_toplevel, on);
	}
	wlr_foreign_toplevel_handle_v1_set_fullscreen(view->wlr_toplevel, view->fullscreen);
}

void toplevels_sync(struct akasha_server *server) {
	struct akasha_view *view;
	wl_list_for_each(view, &server->buffers, link) {
		if (view->wlr_toplevel) {
			wlr_toplevel_place(view);
		}
	}
	wl_list_for_each(view, &server->dialogs, link) {
		if (view->wlr_toplevel) {
			wlr_toplevel_place(view);
		}
	}
}

void toplevel_add(struct akasha_view *view) {
	if (view->toplevel || view->wlr_toplevel || !listed(view)) {
		return;
	}
	struct wlr_ext_foreign_toplevel_handle_v1_state state = state_of(view);
	view->toplevel = wlr_ext_foreign_toplevel_handle_v1_create(
		view->server->foreign_toplevels, &state);
	if (view->toplevel) {
		view->toplevel->data = view;
	}
	wlr_toplevel_add(view);
}

void toplevel_update(struct akasha_view *view) {
	if (view->toplevel) {
		struct wlr_ext_foreign_toplevel_handle_v1_state state = state_of(view);
		wlr_ext_foreign_toplevel_handle_v1_update_state(view->toplevel, &state);
	}
	if (view->wlr_toplevel) {
		wlr_toplevel_names(view);
	}
}

void toplevel_remove(struct akasha_view *view) {
	if (view->capture_scene) {
		/* takes the capture source with it */
		wlr_scene_node_destroy(&view->capture_scene->tree.node);
		view->capture_scene = NULL;
		view->capture_source = NULL;
	}
	if (view->toplevel) {
		wlr_ext_foreign_toplevel_handle_v1_destroy(view->toplevel);
		view->toplevel = NULL;
	}
	wlr_toplevel_remove(view);
}

const char *toplevel_identifier(struct akasha_view *view) {
	return view->toplevel ? view->toplevel->identifier : "";
}

/* A scene of its own holding just this window's surfaces: capturing a node of
 * the main scene would draw whatever else is on screen there, and nothing at
 * all for a hidden buffer. Made on the first request, kept until unmap. */
static void handle_capture_request(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, capture_request);
	struct wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request *request = data;
	struct akasha_view *view = request->toplevel_handle->data;
	struct wlr_surface *surface = view ? view_surface(view) : NULL;
	if (surface && !view->capture_source) {
		view->capture_scene = wlr_scene_create();
		if (!view->capture_scene) {
			return;
		}
		wlr_scene_subsurface_tree_create(&view->capture_scene->tree, surface);
		view->capture_source = wlr_ext_image_capture_source_v1_create_with_scene_node(
			&view->capture_scene->tree.node, wl_display_get_event_loop(server->wl_display),
			server->allocator, server->renderer);
		if (!view->capture_source) {
			wlr_scene_node_destroy(&view->capture_scene->tree.node);
			view->capture_scene = NULL;
		}
	}
	/* a NULL source gives the client an inert one, which fails its captures */
	wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request_accept(request,
		view ? view->capture_source : NULL);
}

void toplevels_init(struct akasha_server *server) {
	struct wl_display *d = server->wl_display;
	server->foreign_toplevels = wlr_ext_foreign_toplevel_list_v1_create(d, 1);
	server->wlr_toplevels = wlr_foreign_toplevel_manager_v1_create(d);
	struct wlr_ext_foreign_toplevel_image_capture_source_manager_v1 *mgr =
		wlr_ext_foreign_toplevel_image_capture_source_manager_v1_create(d, 1);
	server->capture_request.notify = handle_capture_request;
	wl_signal_add(&mgr->events.new_request, &server->capture_request);
}

void toplevels_finish(struct akasha_server *server) {
	wl_list_remove(&server->capture_request.link);
}
