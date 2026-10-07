/* ext-foreign-toplevel-list (windows for taskbars, portals, the overlay) and
 * capturing one window (ext-image-copy-capture with a toplevel source): what
 * window sharing in xdg-desktop-portal-wlr and the overlay's preview use. */
#include <wlr/types/wlr_ext_foreign_toplevel_list_v1.h>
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

void toplevel_add(struct akasha_view *view) {
	if (view->toplevel || !listed(view)) {
		return;
	}
	struct wlr_ext_foreign_toplevel_handle_v1_state state = state_of(view);
	view->toplevel = wlr_ext_foreign_toplevel_handle_v1_create(
		view->server->foreign_toplevels, &state);
	if (view->toplevel) {
		view->toplevel->data = view;
	}
}

void toplevel_update(struct akasha_view *view) {
	if (view->toplevel) {
		struct wlr_ext_foreign_toplevel_handle_v1_state state = state_of(view);
		wlr_ext_foreign_toplevel_handle_v1_update_state(view->toplevel, &state);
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
	struct wlr_ext_foreign_toplevel_image_capture_source_manager_v1 *mgr =
		wlr_ext_foreign_toplevel_image_capture_source_manager_v1_create(d, 1);
	server->capture_request.notify = handle_capture_request;
	wl_signal_add(&mgr->events.new_request, &server->capture_request);
}

void toplevels_finish(struct akasha_server *server) {
	wl_list_remove(&server->capture_request.link);
}
