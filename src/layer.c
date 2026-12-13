#include <stdlib.h>
#include <string.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/util/box.h>
#include "akasha.h"

struct akasha_layer {
	struct wl_list link;
	struct akasha_server *server;
	struct wlr_layer_surface_v1 *layer_surface;
	struct wlr_scene_layer_surface_v1 *scene;
	struct wlr_scene_tree *popups; /* background/bottom: above buffers, follows the surface */
	/* the surface's own tree in scene->tree: what slides (the overlay). Placing
	 * the layer moves scene->tree, never this, so a slide and arranging can't
	 * undo each other */
	struct wlr_scene_node *surface_node;
	enum zwlr_layer_shell_v1_layer layer;
	bool mapped;
	struct wl_listener map;
	struct wl_listener unmap;
	struct wl_listener commit;
	struct wl_listener destroy;
	struct wl_listener new_popup;
};

static void popups_follow(struct akasha_layer *l);

/* the overlay fades in and out (`fade on`); other layer surfaces don't */
static bool is_overlay(struct akasha_layer *l) {
	const char *ns = l->layer_surface->namespace;
	return ns && strcmp(ns, "akasha-overlay") == 0;
}

/* a wallpaper (a background-layer surface: swaybg, any wallpaper client) is up on WO */
static bool has_wallpaper(struct akasha_server *server, struct wlr_output *wo) {
	struct akasha_layer *l;
	wl_list_for_each(l, &server->layers, link) {
		if (l->mapped && l->layer == ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND &&
				l->layer_surface->output == wo) {
			return true;
		}
	}
	return false;
}

/* The output the overlay is open on, when it shows the wallpaper there.
 * Without a wallpaper there's nothing to show: the buffers stay behind it. */
static struct wlr_output *backdrop_output(struct akasha_server *server) {
	if (!server->config.wallpaper_behind_overlay) {
		return NULL;
	}
	struct akasha_layer *l;
	wl_list_for_each(l, &server->layers, link) {
		if (l->mapped && is_overlay(l)) {
			struct wlr_output *wo = l->layer_surface->output;
			return has_wallpaper(server, wo) ? wo : NULL;
		}
	}
	return NULL;
}

/* where a layer surface that names no output goes: the focused pane's output */
static struct akasha_output *default_output(struct akasha_server *server) {
	if (server->focused_pane) {
		return server->focused_pane->output;
	}
	if (wl_list_empty(&server->outputs)) {
		return NULL;
	}
	struct akasha_output *first = wl_container_of(server->outputs.next, first, link);
	return first;
}

/* An overlay opening now shows the wallpaper behind it (for the overlay: it
 * draws its background-wallpaper colour then, else its background) */
bool layers_backdrop_next(struct akasha_server *server) {
	struct akasha_output *output = default_output(server);
	return server->config.wallpaper_behind_overlay && output &&
		has_wallpaper(server, output->wlr_output);
}

/*
 * `wallpaper behind-overlay on`: while the overlay is open, that output's
 * background-layer surfaces (swaybg, or any wallpaper client) and a rect of
 * the background colour are raised just below it, over buffers and bars,
 * if it has a wallpaper (the last one going takes the backdrop with it,
 * the first one coming brings it). Only moved in the scene: buffers stay as
 * they are (not hidden, not suspended), so they're back the moment the
 * overlay goes.
 */
static void backdrop_update(struct akasha_server *server) {
	struct wlr_output *on = backdrop_output(server);
	struct akasha_layer *l;
	wl_list_for_each(l, &server->layers, link) {
		if (l->layer != ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND) {
			continue;
		}
		struct wlr_scene_tree *want = on && l->layer_surface->output == on ?
			server->layer_backdrop : server->layer_background;
		if (l->scene->tree->node.parent != want) {
			wlr_scene_node_reparent(&l->scene->tree->node, want);
		}
	}
	struct akasha_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		if (output->wlr_output == on) {
			struct wlr_box box = output_box(output);
			wlr_scene_node_set_position(&server->backdrop->node, box.x, box.y);
			wlr_scene_rect_set_size(server->backdrop, box.width, box.height);
			wlr_scene_rect_set_color(server->backdrop, server->config.bgcolor);
		}
	}
	wlr_scene_node_set_enabled(&server->backdrop->node, on != NULL);
}

/* For `akashactl wallpaper`: where the backdrop is up and how many surfaces it raised */
const char *layers_backdrop(struct akasha_server *server, int *raised) {
	struct wlr_output *on = backdrop_output(server);
	*raised = 0;
	struct akasha_layer *l;
	wl_list_for_each(l, &server->layers, link) {
		*raised += l->scene->tree->node.parent == server->layer_backdrop;
	}
	return on ? on->name : NULL;
}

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

/*
 * Places layer surfaces and works out each output's usable area. Like sway:
 * surfaces with an exclusive zone go first, top layer down, each shrinking the
 * area; then the rest are placed inside what's left. Re-arranges panes when an
 * output's usable area changes.
 */
void layers_arrange(struct akasha_server *server) {
	if (server->shutting_down) {
		return;
	}
	bool changed = false;
	struct akasha_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		struct wlr_box full = output_box(output);
		struct wlr_box usable = full;
		for (int exclusive = 1; exclusive >= 0; exclusive--) {
			for (int layer = ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY;
					layer >= ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND; layer--) {
				struct akasha_layer *l;
				wl_list_for_each(l, &server->layers, link) {
					struct wlr_layer_surface_v1 *ls = l->layer_surface;
					if (!ls->initialized || ls->output != output->wlr_output ||
							(int)l->layer != layer ||
							(ls->current.exclusive_zone > 0) != exclusive) {
						continue;
					}
					wlr_scene_layer_surface_v1_configure(l->scene, &full, &usable);
					popups_follow(l);
				}
			}
		}
		if (!wlr_box_equal(&usable, &output->usable)) {
			output->usable = usable;
			changed = true;
		}
	}
	backdrop_update(server);
	if (changed) {
		arrange(server);
	}
}

/* Menus of background/bottom surfaces would be under the buffers in the
 * surface's own tree: they live above, at the surface's position */
static void popups_follow(struct akasha_layer *l) {
	int x, y;
	wlr_scene_node_coords(&l->scene->tree->node, &x, &y);
	wlr_scene_node_set_position(&l->popups->node, x, y);
	wlr_scene_node_set_enabled(&l->popups->node, l->mapped);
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
	/* bypassing grabs so the overlay can work mid-drag */
	keyboard_enter(server, l->layer_surface->surface, server->seat->drag != NULL);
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
	/* exclusive zones only count once mapped */
	layers_arrange(l->server);
	idle_inhibit_update(l->server);
	if (wants_keyboard(l)) {
		layer_take_focus(l);
	}
	input_cursor_refresh(l->server);
	if (is_overlay(l)) {
		fade_in(l->server, l->scene->tree, "overlay", l->surface_node,
			l->server->config.slide_x, l->server->config.slide_y);
	}
}

static void handle_unmap(struct wl_listener *listener, void *data) {
	struct akasha_layer *l = wl_container_of(listener, l, unmap);
	l->mapped = false;
	if (is_overlay(l)) {
		fade_out(l->server, l->scene->tree, "overlay",
			l->server->config.slide_x, l->server->config.slide_y);
	}
	layer_drop_focus(l);
	layers_arrange(l->server);
	idle_inhibit_update(l->server);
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
	popup_create(l->server, data, l->layer < ZWLR_LAYER_SHELL_V1_LAYER_TOP ?
		l->popups : l->scene->tree);
}

static void handle_destroy(struct wl_listener *listener, void *data) {
	struct akasha_layer *l = wl_container_of(listener, l, destroy);
	struct akasha_server *server = l->server;
	bool was_mapped = l->mapped;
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
	wlr_scene_node_destroy(&l->popups->node);
	free(l);
	if (was_mapped) {
		layers_arrange(server);
	}
}

static void handle_new_surface(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, new_layer_surface);
	struct wlr_layer_surface_v1 *ls = data;

	if (!ls->output) {
		struct akasha_output *target = default_output(server);
		if (!target) {
			wlr_layer_surface_v1_destroy(ls);
			return;
		}
		ls->output = target->wlr_output;
	}

	struct akasha_layer *l = calloc(1, sizeof(*l));
	l->server = server;
	l->layer_surface = ls;
	l->layer = ls->pending.layer;
	l->scene = wlr_scene_layer_surface_v1_create(layer_tree(server, l->layer), ls);
	ls->data = l->scene->tree;
	/* wlroots makes the surface's tree first, popups go after it */
	l->surface_node = wl_container_of(l->scene->tree->children.next, l->surface_node, link);
	l->popups = wlr_scene_tree_create(server->layer_popups);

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

/*
 * An output went away (unplugged or disabled). wlroots doesn't track a layer
 * surface's output, so close them here: bars and wallpapers get `closed` and
 * come back when the output does.
 */
void layers_output_gone(struct akasha_server *server, struct wlr_output *wo) {
	struct akasha_layer *l, *tmp;
	wl_list_for_each_safe(l, tmp, &server->layers, link) {
		if (l->layer_surface->output == wo) {
			wlr_layer_surface_v1_destroy(l->layer_surface);
		}
	}
}

/* For tests and scripts: each layer surface as namespace, layer, output, mapped|unmapped */
void layers_list(struct akasha_server *server,
		void (*each)(void *data, const char *const *fields, size_t n), void *data) {
	static const char *const names[] = { "background", "bottom", "top", "overlay" };
	struct akasha_layer *l;
	wl_list_for_each(l, &server->layers, link) {
		struct wlr_layer_surface_v1 *ls = l->layer_surface;
		const char *f[] = { ls->namespace ? ls->namespace : "",
			l->layer < LENGTH(names) ? names[l->layer] : "?",
			ls->output ? ls->output->name : "", l->mapped ? "mapped" : "unmapped" };
		each(data, f, LENGTH(f));
	}
}
