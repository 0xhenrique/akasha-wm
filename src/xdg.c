#include <stdlib.h>
#include <wlr/types/wlr_server_decoration.h>
#include "akasha.h"

struct akasha_popup {
	struct wlr_xdg_popup *xdg_popup;
	struct wl_listener commit;
	struct wl_listener destroy;
};

static void handle_map(struct wl_listener *listener, void *data) {
	struct akasha_view *view = wl_container_of(listener, view, map);
	view_handle_map(view);
}

static void handle_unmap(struct wl_listener *listener, void *data) {
	struct akasha_view *view = wl_container_of(listener, view, unmap);
	view_handle_unmap(view);
}

static void handle_commit(struct wl_listener *listener, void *data) {
	struct akasha_view *view = wl_container_of(listener, view, commit);
	struct wlr_xdg_toplevel *t = view->xdg_toplevel;

	if (t->base->initial_commit) {
		if (t->parent) {
			wlr_xdg_toplevel_set_size(t, 0, 0);
		} else {
			struct wlr_box box = new_buffer_box(view->server);
			wlr_xdg_toplevel_set_size(t, box.width, box.height);
			view_set_maximized(view);
		}
		if (view->decoration) {
			wlr_xdg_toplevel_decoration_v1_set_mode(view->decoration,
				WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
		}
		return;
	}

	if (view->mapped && view->is_dialog) {
		dialog_center(view);
	} else if (view->mapped) {
		buffer_reposition(view);
	}
}

static void handle_request_maximize(struct wl_listener *listener, void *data) {
	struct akasha_view *view = wl_container_of(listener, view, request_maximize);
	if (view->xdg_toplevel->base->initialized) {
		wlr_xdg_surface_schedule_configure(view->xdg_toplevel->base);
	}
}

static void handle_request_fullscreen(struct wl_listener *listener, void *data) {
	struct akasha_view *view = wl_container_of(listener, view, request_fullscreen);
	struct wlr_xdg_toplevel *t = view->xdg_toplevel;
	if (!t->base->initialized) {
		return;
	}
	if (!view->is_dialog) {
		wlr_xdg_toplevel_set_fullscreen(t, t->requested.fullscreen);
	} else {
		wlr_xdg_surface_schedule_configure(t->base);
	}
}

static void handle_destroy(struct wl_listener *listener, void *data) {
	struct akasha_view *view = wl_container_of(listener, view, destroy);
	wl_list_remove(&view->map.link);
	wl_list_remove(&view->unmap.link);
	wl_list_remove(&view->commit.link);
	wl_list_remove(&view->destroy.link);
	wl_list_remove(&view->request_maximize.link);
	wl_list_remove(&view->request_fullscreen.link);
	wl_list_remove(&view->set_app_id.link);
	wl_list_remove(&view->set_title.link);
	wl_list_remove(&view->set_parent.link);
	free(view->name);
	free(view->custom_name);
	free(view);
}

static void handle_new_toplevel(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, new_xdg_toplevel);
	struct wlr_xdg_toplevel *xdg_toplevel = data;

	struct akasha_view *view = calloc(1, sizeof(*view));
	view->server = server;
	view->type = VIEW_XDG;
	view->xdg_toplevel = xdg_toplevel;
	wl_list_init(&view->link);
	view->scene_tree =
		wlr_scene_xdg_surface_create(server->layer_buffers, xdg_toplevel->base);
	view->scene_tree->node.data = view;
	xdg_toplevel->base->data = view->scene_tree;

	struct wlr_surface *surface = xdg_toplevel->base->surface;
	view->map.notify = handle_map;
	wl_signal_add(&surface->events.map, &view->map);
	view->unmap.notify = handle_unmap;
	wl_signal_add(&surface->events.unmap, &view->unmap);
	view->commit.notify = handle_commit;
	wl_signal_add(&surface->events.commit, &view->commit);

	view->destroy.notify = handle_destroy;
	wl_signal_add(&xdg_toplevel->events.destroy, &view->destroy);
	view->request_maximize.notify = handle_request_maximize;
	wl_signal_add(&xdg_toplevel->events.request_maximize, &view->request_maximize);
	view->request_fullscreen.notify = handle_request_fullscreen;
	wl_signal_add(&xdg_toplevel->events.request_fullscreen, &view->request_fullscreen);
	view->set_app_id.notify = view_handle_set_app_id;
	wl_signal_add(&xdg_toplevel->events.set_app_id, &view->set_app_id);
	view->set_title.notify = view_handle_set_title;
	wl_signal_add(&xdg_toplevel->events.set_title, &view->set_title);
	view->set_parent.notify = view_handle_set_parent;
	wl_signal_add(&xdg_toplevel->events.set_parent, &view->set_parent);
}

static void handle_decoration_request_mode(struct wl_listener *listener, void *data) {
	struct akasha_view *view =
		wl_container_of(listener, view, decoration_request_mode);
	if (view->xdg_toplevel->base->initialized) {
		wlr_xdg_toplevel_decoration_v1_set_mode(view->decoration,
			WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
	}
}

static void handle_decoration_destroy(struct wl_listener *listener, void *data) {
	struct akasha_view *view = wl_container_of(listener, view, decoration_destroy);
	wl_list_remove(&view->decoration_request_mode.link);
	wl_list_remove(&view->decoration_destroy.link);
	view->decoration = NULL;
}

static void handle_new_decoration(struct wl_listener *listener, void *data) {
	struct wlr_xdg_toplevel_decoration_v1 *decoration = data;
	struct akasha_view *view = view_from_xdg_toplevel(decoration->toplevel);
	if (!view) {
		return;
	}
	view->decoration = decoration;
	view->decoration_request_mode.notify = handle_decoration_request_mode;
	wl_signal_add(&decoration->events.request_mode, &view->decoration_request_mode);
	view->decoration_destroy.notify = handle_decoration_destroy;
	wl_signal_add(&decoration->events.destroy, &view->decoration_destroy);
	handle_decoration_request_mode(&view->decoration_request_mode, decoration);
}

static void handle_popup_commit(struct wl_listener *listener, void *data) {
	struct akasha_popup *popup = wl_container_of(listener, popup, commit);
	if (popup->xdg_popup->base->initial_commit) {
		wlr_xdg_surface_schedule_configure(popup->xdg_popup->base);
	}
}

static void handle_popup_destroy(struct wl_listener *listener, void *data) {
	struct akasha_popup *popup = wl_container_of(listener, popup, destroy);
	wl_list_remove(&popup->commit.link);
	wl_list_remove(&popup->destroy.link);
	free(popup);
}

void popup_create(struct wlr_xdg_popup *xdg_popup, struct wlr_scene_tree *parent_tree) {
	struct akasha_popup *popup = calloc(1, sizeof(*popup));
	popup->xdg_popup = xdg_popup;
	xdg_popup->base->data = wlr_scene_xdg_surface_create(parent_tree, xdg_popup->base);

	popup->commit.notify = handle_popup_commit;
	wl_signal_add(&xdg_popup->base->surface->events.commit, &popup->commit);
	popup->destroy.notify = handle_popup_destroy;
	wl_signal_add(&xdg_popup->events.destroy, &popup->destroy);
}

static void handle_new_popup(struct wl_listener *listener, void *data) {
	struct wlr_xdg_popup *xdg_popup = data;
	struct wlr_xdg_surface *parent = xdg_popup->parent ?
		wlr_xdg_surface_try_from_wlr_surface(xdg_popup->parent) : NULL;
	if (parent) {
		popup_create(xdg_popup, parent->data);
	}
}

void xdg_init(struct akasha_server *server) {
	server->xdg_shell = wlr_xdg_shell_create(server->wl_display, 6);
	server->new_xdg_toplevel.notify = handle_new_toplevel;
	wl_signal_add(&server->xdg_shell->events.new_toplevel, &server->new_xdg_toplevel);
	server->new_xdg_popup.notify = handle_new_popup;
	wl_signal_add(&server->xdg_shell->events.new_popup, &server->new_xdg_popup);

	/* for GTK3 */
	wlr_server_decoration_manager_set_default_mode(
		wlr_server_decoration_manager_create(server->wl_display),
		WLR_SERVER_DECORATION_MANAGER_MODE_SERVER);

	server->decoration_mgr = wlr_xdg_decoration_manager_v1_create(server->wl_display);
	server->new_decoration.notify = handle_new_decoration;
	wl_signal_add(&server->decoration_mgr->events.new_toplevel_decoration,
		&server->new_decoration);
}

void xdg_finish(struct akasha_server *server) {
	wl_list_remove(&server->new_xdg_toplevel.link);
	wl_list_remove(&server->new_xdg_popup.link);
	wl_list_remove(&server->new_decoration.link);
}
