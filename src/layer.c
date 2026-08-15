#include <stdlib.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include "akasha.h"

struct akasha_layer {
	struct wl_list link;
	struct akasha_server *server;
	struct wlr_layer_surface_v1 *layer_surface;
	struct wlr_scene_layer_surface_v1 *scene;
	enum zwlr_layer_shell_v1_layer layer;
	bool mapped;
	struct wl_listener map;
	struct wl_listener unmap;
	struct wl_listener commit;
	struct wl_listener destroy;
	struct wl_listener new_popup;
};

static struct wlr_scene_tree *layer_tree(struct akasha_server *server,
		enum zwlr_layer_shell_v1_layer layer) {
	switch (layer) {
	case ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND:
		return server->layer_background;
	case ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM:
		return server->layer_bottom;
	case ZWLR_LAYER_SHELL_V1_LAYER_TOP:
		return server->layer_top;
	case ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY:
	default:
		return server->layer_overlay;
	}
}

void layers_arrange(struct akasha_server *server) {
	struct akasha_layer *l;
	wl_list_for_each(l, &server->layers, link) {
		if (!l->layer_surface->initialized || !l->layer_surface->output) {
			continue;
		}
		struct wlr_box full;
		wlr_output_layout_get_box(server->output_layout, l->layer_surface->output, &full);
		struct wlr_box usable = full;
		wlr_scene_layer_surface_v1_configure(l->scene, &full, &usable);
	}
}

static bool wants_keyboard(struct akasha_layer *l) {
	return l->layer_surface->current.keyboard_interactive ==
			ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE &&
		l->layer >= ZWLR_LAYER_SHELL_V1_LAYER_TOP;
}

static void layer_take_focus(struct akasha_layer *l) {
	struct akasha_server *server = l->server;
	server->layer_focus = l->layer_surface->surface;
	if (server->locked) {
		return;
	}
	struct wlr_keyboard *kb = wlr_seat_get_keyboard(server->seat);
	/* wlr_seat_keyboard_enter bypasses grabs so the overlay can work mid-drag. */
	(server->seat->drag ? wlr_seat_keyboard_enter : wlr_seat_keyboard_notify_enter)(
		server->seat, l->layer_surface->surface,
		kb ? kb->keycodes : NULL, kb ? kb->num_keycodes : 0,
		kb ? &kb->modifiers : NULL);
}

static void layer_drop_focus(struct akasha_layer *l) {
	struct akasha_server *server = l->server;
	if (server->layer_focus != l->layer_surface->surface) {
		return;
	}
	server->layer_focus = NULL;
	if (server->locked) {
		return;
	}
	wlr_seat_keyboard_notify_clear_focus(server->seat);
	refocus(server);
}

static void handle_map(struct wl_listener *listener, void *data) {
	struct akasha_layer *l = wl_container_of(listener, l, map);
	l->mapped = true;
	if (wants_keyboard(l)) {
		layer_take_focus(l);
	}
	input_cursor_refresh(l->server);
}

static void handle_unmap(struct wl_listener *listener, void *data) {
	struct akasha_layer *l = wl_container_of(listener, l, unmap);
	l->mapped = false;
	layer_drop_focus(l);
	input_cursor_refresh(l->server);
}

static void handle_commit(struct wl_listener *listener, void *data) {
	struct akasha_layer *l = wl_container_of(listener, l, commit);
	struct wlr_layer_surface_v1 *ls = l->layer_surface;

	if (ls->current.committed & WLR_LAYER_SURFACE_V1_STATE_LAYER &&
			ls->current.layer != l->layer) {
		l->layer = ls->current.layer;
		wlr_scene_node_reparent(&l->scene->tree->node, layer_tree(l->server, l->layer));
	}
	if (ls->initial_commit || ls->current.committed) {
		layers_arrange(l->server);
	}
	if (l->mapped && ls->current.committed & WLR_LAYER_SURFACE_V1_STATE_KEYBOARD_INTERACTIVITY) {
		if (wants_keyboard(l)) {
			layer_take_focus(l);
		} else {
			layer_drop_focus(l);
		}
	}
}

static void handle_new_popup(struct wl_listener *listener, void *data) {
	struct akasha_layer *l = wl_container_of(listener, l, new_popup);
	popup_create(l->server, data, l->scene->tree);
}

static void handle_destroy(struct wl_listener *listener, void *data) {
	struct akasha_layer *l = wl_container_of(listener, l, destroy);
	if (l->mapped) {
		l->mapped = false;
		layer_drop_focus(l);
	}
	wl_list_remove(&l->map.link);
	wl_list_remove(&l->unmap.link);
	wl_list_remove(&l->commit.link);
	wl_list_remove(&l->destroy.link);
	wl_list_remove(&l->new_popup.link);
	wl_list_remove(&l->link);
	free(l);
}

static void handle_new_surface(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, new_layer_surface);
	struct wlr_layer_surface_v1 *ls = data;

	if (!ls->output) {
		if (wl_list_empty(&server->outputs)) {
			wlr_layer_surface_v1_destroy(ls);
			return;
		}
		struct akasha_output *target = server->focused_pane ? server->focused_pane->output :
			wl_container_of(server->outputs.next, target, link);
		ls->output = target->wlr_output;
	}

	struct akasha_layer *l = calloc(1, sizeof(*l));
	l->server = server;
	l->layer_surface = ls;
	l->layer = ls->pending.layer;
	l->scene = wlr_scene_layer_surface_v1_create(layer_tree(server, l->layer), ls);
	ls->data = l->scene->tree;

	l->map.notify = handle_map;
	wl_signal_add(&ls->surface->events.map, &l->map);
	l->unmap.notify = handle_unmap;
	wl_signal_add(&ls->surface->events.unmap, &l->unmap);
	l->commit.notify = handle_commit;
	wl_signal_add(&ls->surface->events.commit, &l->commit);
	l->destroy.notify = handle_destroy;
	wl_signal_add(&ls->events.destroy, &l->destroy);
	l->new_popup.notify = handle_new_popup;
	wl_signal_add(&ls->events.new_popup, &l->new_popup);
	wl_list_insert(server->layers.prev, &l->link);
}

void layer_init(struct akasha_server *server) {
	wl_list_init(&server->layers);
	server->layer_shell = wlr_layer_shell_v1_create(server->wl_display, 4);
	server->new_layer_surface.notify = handle_new_surface;
	wl_signal_add(&server->layer_shell->events.new_surface, &server->new_layer_surface);
}

void layer_finish(struct akasha_server *server) {
	wl_list_remove(&server->new_layer_surface.link);
}
