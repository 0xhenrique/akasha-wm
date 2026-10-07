#include <stdlib.h>
#include <wlr/xcursor.h>
#include "akasha.h"

static void handle_map(struct wl_listener *listener, void *data) {
	struct akasha_view *view = wl_container_of(listener, view, map);
	struct akasha_server *server = view->server;
	struct wlr_xwayland_surface *xs = view->xsurface;

	view->surface_tree = wlr_scene_subsurface_tree_create(view->scene_tree, xs->surface);
	view->unmanaged = xs->override_redirect;

	if (view->unmanaged) {
		/* X11 menus and tooltips position themselves in layout coordinates. */
		wlr_scene_node_reparent(&view->scene_tree->node, server->layer_unmanaged);
		wlr_scene_node_set_position(&view->scene_tree->node, xs->x, xs->y);
		if (!server->layer_focus && !server->locked &&
				wlr_xwayland_surface_override_redirect_wants_focus(xs)) {
			keyboard_enter(server, xs->surface, false);
		}
		return;
	}
	view_handle_map(view);
}

static void handle_unmap(struct wl_listener *listener, void *data) {
	struct akasha_view *view = wl_container_of(listener, view, unmap);
	if (view->surface_tree) {
		wlr_scene_node_destroy(&view->surface_tree->node);
		view->surface_tree = NULL;
	}
	if (view->unmanaged) {
		view->unmanaged = false;
		wlr_scene_node_reparent(&view->scene_tree->node,
			view->server->layer_buffers);
		refocus(view->server);
		return;
	}
	view_handle_unmap(view);
}

static void handle_associate(struct wl_listener *listener, void *data) {
	struct akasha_view *view = wl_container_of(listener, view, associate);
	struct wlr_surface *surface = view->xsurface->surface;
	view->map.notify = handle_map;
	wl_signal_add(&surface->events.map, &view->map);
	view->unmap.notify = handle_unmap;
	wl_signal_add(&surface->events.unmap, &view->unmap);
	view->associated = true;
}

static void handle_dissociate(struct wl_listener *listener, void *data) {
	struct akasha_view *view = wl_container_of(listener, view, dissociate);
	wl_list_remove(&view->map.link);
	wl_list_remove(&view->unmap.link);
	view->associated = false;
}

/* Size future buffers before the first map so they don't draw twice */
static void handle_map_request(struct wl_listener *listener, void *data) {
	struct akasha_view *view = wl_container_of(listener, view, map_request);
	struct wlr_xwayland_surface *xs = view->xsurface;
	view->created_msec = now_msec(); /* when it asks to appear */
	if (xs->override_redirect || xs->parent || view_rule_floats(view)) {
		return;
	}
	struct wlr_box box = new_buffer_box(view->server);
	if (!wlr_box_empty(&box)) {
		wlr_xwayland_surface_configure(xs, box.x, box.y, box.width, box.height);
	}
	wlr_xwayland_surface_set_maximized(xs, true, true);
}

static void handle_request_configure(struct wl_listener *listener, void *data) {
	struct akasha_view *view = wl_container_of(listener, view, request_configure);
	struct wlr_xwayland_surface_configure_event *event = data;
	struct wlr_xwayland_surface *xs = view->xsurface;

	if (!view->mapped || view->unmanaged) {
		wlr_xwayland_surface_configure(xs, event->x, event->y,
			event->width, event->height);
		if (view->unmanaged) {
			wlr_scene_node_set_position(&view->scene_tree->node,
				event->x, event->y);
		}
		return;
	}
	if (view->is_dialog) {
		wlr_xwayland_surface_configure(xs, xs->x, xs->y,
			event->width, event->height);
		dialog_center(view);
		return;
	}
	if (view->pane) {
		struct wlr_box box = view->pane->box;
		view_place(view, box.x, box.y, box.width, box.height);
	} else {
		wlr_xwayland_surface_configure(xs, xs->x, xs->y, xs->width, xs->height);
	}
}

static void handle_set_geometry(struct wl_listener *listener, void *data) {
	struct akasha_view *view = wl_container_of(listener, view, set_geometry);
	if (view->unmanaged) {
		wlr_scene_node_set_position(&view->scene_tree->node,
			view->xsurface->x, view->xsurface->y);
	}
}

/* X11 apps must not switch buffers on their own. */
static void handle_request_activate(struct wl_listener *listener, void *data) {
	struct akasha_view *view = wl_container_of(listener, view, request_activate);
	struct akasha_server *server = view->server;
	/* only buffers in sight: X11 has no tokens to tell a launch from an app jumping in */
	if (view->mapped && !view->unmanaged && !server->locked &&
			view_root(view)->pane) {
		view_activate(view);
	}
}

static void handle_request_fullscreen(struct wl_listener *listener, void *data) {
	struct akasha_view *view = wl_container_of(listener, view, request_fullscreen);
	/* before mapping, view_attach honors it */
	if (view->mapped && !view->is_dialog) {
		view_request_fullscreen(view, view->xsurface->fullscreen);
	}
}

static void handle_destroy(struct wl_listener *listener, void *data) {
	struct akasha_view *view = wl_container_of(listener, view, destroy);
	if (view->associated) {
		wl_list_remove(&view->map.link);
		wl_list_remove(&view->unmap.link);
	}
	wl_list_remove(&view->destroy.link);
	wl_list_remove(&view->associate.link);
	wl_list_remove(&view->dissociate.link);
	wl_list_remove(&view->request_configure.link);
	wl_list_remove(&view->request_activate.link);
	wl_list_remove(&view->request_fullscreen.link);
	wl_list_remove(&view->set_app_id.link);
	wl_list_remove(&view->set_title.link);
	wl_list_remove(&view->set_parent.link);
	wl_list_remove(&view->set_geometry.link);
	wl_list_remove(&view->map_request.link);

	toplevel_remove(view); /* normally gone at unmap already */
	view_release_children(view);
	if (view->server->focused == view) {
		view->server->focused = NULL;
	}
	wlr_scene_node_destroy(&view->scene_tree->node);
	view->xsurface->data = NULL;
	free(view->name);
	free(view->custom_name);
	free(view);
}

static void handle_new_surface(struct wl_listener *listener, void *data) {
	struct akasha_server *server =
		wl_container_of(listener, server, xwayland_new_surface);
	struct wlr_xwayland_surface *xs = data;

	struct akasha_view *view = calloc(1, sizeof(*view));
	view->server = server;
	view->type = VIEW_XWAYLAND;
	view->xsurface = xs;
	xs->data = view;
	wl_list_init(&view->link);
	view->scene_tree = wlr_scene_tree_create(server->layer_buffers);
	view->scene_tree->node.data = view;

	view->destroy.notify = handle_destroy;
	wl_signal_add(&xs->events.destroy, &view->destroy);
	view->associate.notify = handle_associate;
	wl_signal_add(&xs->events.associate, &view->associate);
	view->dissociate.notify = handle_dissociate;
	wl_signal_add(&xs->events.dissociate, &view->dissociate);
	view->request_configure.notify = handle_request_configure;
	wl_signal_add(&xs->events.request_configure, &view->request_configure);
	view->request_activate.notify = handle_request_activate;
	wl_signal_add(&xs->events.request_activate, &view->request_activate);
	view->request_fullscreen.notify = handle_request_fullscreen;
	wl_signal_add(&xs->events.request_fullscreen, &view->request_fullscreen);
	view->set_app_id.notify = view_handle_set_app_id;
	wl_signal_add(&xs->events.set_class, &view->set_app_id);
	view->set_title.notify = view_handle_set_title;
	wl_signal_add(&xs->events.set_title, &view->set_title);
	view->set_parent.notify = view_handle_set_parent;
	wl_signal_add(&xs->events.set_parent, &view->set_parent);
	view->set_geometry.notify = handle_set_geometry;
	wl_signal_add(&xs->events.set_geometry, &view->set_geometry);
	view->map_request.notify = handle_map_request;
	wl_signal_add(&xs->events.map_request, &view->map_request);
}

/* X11 windows without a cursor of their own show this one */
void xwayland_update_cursor(struct akasha_server *server) {
	if (!server->xwayland) {
		return;
	}
	struct wlr_xcursor *xcursor =
		wlr_xcursor_manager_get_xcursor(server->cursor_mgr, "default", 1);
	if (xcursor) {
		struct wlr_xcursor_image *image = xcursor->images[0];
		wlr_xwayland_set_cursor(server->xwayland,
			wlr_xcursor_image_get_buffer(image),
			image->hotspot_x, image->hotspot_y);
	}
}

static void handle_ready(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, xwayland_ready);
	wlr_xwayland_set_seat(server->xwayland, server->seat);
	xwayland_update_cursor(server);
	alog("Xwayland ready on DISPLAY=%s", server->xwayland->display_name);
}

void xwayland_init(struct akasha_server *server) {
	if (server->config.xwayland == XWAYLAND_OFF) {
		unsetenv("DISPLAY");
		return;
	}
	/* Lazy starts it on the first X11 client, which can then race its window
	 * manager and occasionally not show up */
	server->xwayland = wlr_xwayland_create(server->wl_display, server->compositor,
		server->config.xwayland == XWAYLAND_LAZY);
	if (!server->xwayland) {
		alog("failed to start Xwayland; X11 apps won't work");
		unsetenv("DISPLAY");
		return;
	}
	server->xwayland_ready.notify = handle_ready;
	wl_signal_add(&server->xwayland->events.ready, &server->xwayland_ready);
	server->xwayland_new_surface.notify = handle_new_surface;
	wl_signal_add(&server->xwayland->events.new_surface, &server->xwayland_new_surface);
	setenv("DISPLAY", server->xwayland->display_name, true);
}

void xwayland_finish(struct akasha_server *server) {
	if (!server->xwayland) {
		return;
	}
	wl_list_remove(&server->xwayland_ready.link);
	wl_list_remove(&server->xwayland_new_surface.link);
	wlr_xwayland_destroy(server->xwayland);
}
