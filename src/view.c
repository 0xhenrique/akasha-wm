#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fnmatch.h>
#include <wlr/util/edges.h>
#ifdef XWAYLAND
#include <xcb/xcb.h>
#endif
#include "akasha.h"

struct akasha_view *view_from_xdg_toplevel(struct wlr_xdg_toplevel *t) {
	struct wlr_scene_tree *tree = t->base->data;
	return tree ? tree->node.data : NULL;
}

struct wlr_surface *view_surface(struct akasha_view *view) {
	switch (view->type) {
	case VIEW_XDG:
		return view->xdg_toplevel->base->surface;
#ifdef XWAYLAND
	case VIEW_XWAYLAND:
		return view->xsurface->surface;
#endif
	}
	return NULL;
}

/* the parent the app set */
static struct akasha_view *view_app_parent(struct akasha_view *view) {
	switch (view->type) {
	case VIEW_XDG:
		return view->xdg_toplevel->parent ?
			view_from_xdg_toplevel(view->xdg_toplevel->parent) : NULL;
#ifdef XWAYLAND
	case VIEW_XWAYLAND:
		return view->xsurface->parent ? view->xsurface->parent->data : NULL;
#endif
	}
	return NULL;
}

/* a floating window (window rule) hangs off the buffer it opened over */
static struct akasha_view *view_parent(struct akasha_view *view) {
	struct akasha_view *parent = view_app_parent(view);
	return parent ? parent : view->floating ? view->float_parent : NULL;
}

const char *view_app_id(struct akasha_view *view) {
	switch (view->type) {
	case VIEW_XDG:
		return view->xdg_toplevel->app_id;
#ifdef XWAYLAND
	case VIEW_XWAYLAND:
		return view->xsurface->class ? view->xsurface->class :
			view->xsurface->instance;
#endif
	}
	return NULL;
}

struct wlr_box view_geometry(struct akasha_view *view) {
	switch (view->type) {
	case VIEW_XDG:
		return view->xdg_toplevel->base->geometry;
#ifdef XWAYLAND
	case VIEW_XWAYLAND:
		return (struct wlr_box){ 0, 0,
			view->xsurface->width, view->xsurface->height };
#endif
	}
	return (struct wlr_box){ 0 };
}

void view_place(struct akasha_view *view, int x, int y, int w, int h) {
	struct wlr_box geo = view_geometry(view);
	int px = 0, py = 0;
	struct wlr_scene_tree *parent = view->scene_tree->node.parent;
	if (parent) {
		wlr_scene_node_coords(&parent->node, &px, &py);
	}
	wlr_scene_node_set_position(&view->scene_tree->node,
		x - geo.x - px, y - geo.y - py);

	switch (view->type) {
	case VIEW_XDG:
		if (w > 0 && h > 0 && (w != view->req_w || h != view->req_h)) {
			view->req_w = w;
			view->req_h = h;
			wlr_xdg_toplevel_set_size(view->xdg_toplevel, w, h);
		}
		break;
#ifdef XWAYLAND
	case VIEW_XWAYLAND: {
		/* Needed because X11 clients compute menus/input from absolute position */
		struct wlr_xwayland_surface *xs = view->xsurface;
		int cw = w > 0 ? w : xs->width, ch = h > 0 ? h : xs->height;
		if (x != xs->x || y != xs->y || cw != xs->width || ch != xs->height) {
			wlr_xwayland_surface_configure(xs, x, y, cw, ch);
		}
		break;
	}
#endif
	}
}

static void view_set_activated(struct akasha_view *view, bool activated) {
	toplevel_set_activated(view, activated);
	switch (view->type) {
	case VIEW_XDG:
		wlr_xdg_toplevel_set_activated(view->xdg_toplevel, activated);
		break;
#ifdef XWAYLAND
	case VIEW_XWAYLAND:
		wlr_xwayland_surface_activate(view->xsurface, activated);
		if (activated) {
			wlr_xwayland_surface_restack(view->xsurface, NULL,
				XCB_STACK_MODE_ABOVE);
		}
		break;
#endif
	}
}

void view_set_maximized(struct akasha_view *view) {
	switch (view->type) {
	case VIEW_XDG:
		wlr_xdg_toplevel_set_maximized(view->xdg_toplevel, true);
		wlr_xdg_toplevel_set_tiled(view->xdg_toplevel, WLR_EDGE_TOP |
			WLR_EDGE_BOTTOM | WLR_EDGE_LEFT | WLR_EDGE_RIGHT);
		break;
#ifdef XWAYLAND
	case VIEW_XWAYLAND:
		wlr_xwayland_surface_set_maximized(view->xsurface, true, true);
		break;
#endif
	}
}

static void view_send_fullscreen(struct akasha_view *view, bool on) {
	switch (view->type) {
	case VIEW_XDG:
		wlr_xdg_toplevel_set_fullscreen(view->xdg_toplevel, on);
		break;
#ifdef XWAYLAND
	case VIEW_XWAYLAND:
		wlr_xwayland_surface_set_fullscreen(view->xsurface, on);
		break;
#endif
	}
}

static bool view_wants_fullscreen(struct akasha_view *view) {
	switch (view->type) {
	case VIEW_XDG:
		return view->xdg_toplevel->requested.fullscreen;
#ifdef XWAYLAND
	case VIEW_XWAYLAND:
		return view->xsurface->fullscreen;
#endif
	}
	return false;
}

/* X11 windows can name the launch they come from */
static const char *view_startup_id(struct akasha_view *view) {
#ifdef XWAYLAND
	if (view->type == VIEW_XWAYLAND) {
		return view->xsurface->startup_id;
	}
#endif
	return NULL;
}

/* A buffer stays fullscreen while it's in a pane and no other pane on its output has focus */
static bool fullscreen_allowed(struct akasha_view *view) {
	struct akasha_pane *focused = view->server->focused_pane;
	return view->mapped && !view->is_dialog && view->pane &&
		(!focused || focused == view->pane || focused->output != view->pane->output);
}

static void view_set_fullscreen(struct akasha_view *view, bool on) {
	view_send_fullscreen(view, on);
	if (view->fullscreen != on) {
		view->fullscreen = on;
		/* dialogs are children of the buffer's tree, so they come along */
		wlr_scene_node_reparent(&view->scene_tree->node,
			on ? view->server->layer_fullscreen : view->server->layer_buffers);
	}
}

/* From the client or the fullscreen action; refused (and the client told) if not allowed */
void view_request_fullscreen(struct akasha_view *view, bool on) {
	struct akasha_server *server = view->server;
	if (on && !fullscreen_allowed(view)) {
		view_send_fullscreen(view, false);
		return;
	}
	if (on) {
		/* one per output */
		struct akasha_view *other;
		wl_list_for_each(other, &server->buffers, link) {
			if (other != view && other->fullscreen && other->pane &&
					other->pane->output == view->pane->output) {
				view_set_fullscreen(other, false);
			}
		}
	}
	view_set_fullscreen(view, on);
	arrange(server);
}

void view_close(struct akasha_view *view) {
	switch (view->type) {
	case VIEW_XDG:
		wlr_xdg_toplevel_send_close(view->xdg_toplevel);
		break;
#ifdef XWAYLAND
	case VIEW_XWAYLAND:
		wlr_xwayland_surface_close(view->xsurface);
		break;
#endif
	}
}

struct akasha_view *view_root(struct akasha_view *view) {
	struct akasha_view *parent;
	while ((parent = view_parent(view)) != NULL) {
		view = parent;
	}
	return view;
}

struct akasha_view *buffer_current(struct akasha_server *server) {
	return server->focused_pane ? server->focused_pane->view : NULL;
}

struct wlr_box output_box(struct akasha_output *output) {
	struct wlr_box box = { 0 };
	wlr_output_layout_get_box(output->server->output_layout, output->wlr_output, &box);
	return box;
}

/* Where panes go: the output minus bars, as layers_arrange last worked it out */
struct wlr_box output_usable(struct akasha_output *output) {
	struct wlr_box full = output_box(output);
	struct wlr_box usable;
	if (wlr_box_intersection(&usable, &full, &output->usable)) {
		return usable;
	}
	return full;
}

struct wlr_box primary_box(struct akasha_server *server) {
	if (server->focused_pane) {
		return output_usable(server->focused_pane->output);
	}
	struct akasha_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		if (output->root) {
			return output_usable(output);
		}
	}
	return (struct wlr_box){ 0 };
}

/* Where a new buffer will appear */
struct wlr_box new_buffer_box(struct akasha_server *server) {
	return server->focused_pane ? server->focused_pane->box : primary_box(server);
}

static char *str_printf(const char *fmt, const char *s, unsigned n) {
	int len = snprintf(NULL, 0, fmt, s, n);
	char *out = malloc(len + 1);
	if (out) {
		snprintf(out, len + 1, fmt, s, n);
	}
	return out;
}

static bool buffer_name_taken(struct akasha_server *server,
		struct akasha_view *self, const char *name) {
	struct akasha_view *view;
	wl_list_for_each(view, &server->buffers, link) {
		if (view != self && view->name && strcmp(view->name, name) == 0) {
			return true;
		}
	}
	return false;
}

const char *view_title(struct akasha_view *view) {
	switch (view->type) {
	case VIEW_XDG:
		return view->xdg_toplevel->title;
#ifdef XWAYLAND
	case VIEW_XWAYLAND:
		return view->xsurface->title;
#endif
	}
	return NULL;
}

/* e.g. org.gnome.Nautilus -> nautilus, Alacritty -> alacritty, Gimp (WM_CLASS) -> gimp etc */
static char *short_app_id(const char *app_id) {
	const char *start = app_id;
	const char *first_dot = strchr(app_id, '.');
	if (first_dot && strchr(first_dot + 1, '.')) {
		start = strrchr(app_id, '.') + 1;
	}
	if (!*start) {
		start = app_id;
	}
	char *out = strdup(start);
	for (char *p = out; p && *p; p++) {
		if (*p >= 'A' && *p <= 'Z') {
			*p += 'a' - 'A';
		}
	}
	return out;
}

static void buffer_set_name(struct akasha_view *view, char *name) {
	if (view->name && name && strcmp(view->name, name) != 0) {
		const char *f[] = { "renamed", view->name, name };
		ipc_event(view->server, f, 3);
	}
	free(view->name);
	view->name = name;
}

static void buffer_update_name(struct akasha_view *view) {
	struct akasha_server *server = view->server;
	const char *app_id = view_app_id(view);
	char *name = NULL;

	if (view->custom_name) {
		name = strdup(view->custom_name);
	} else if (app_id && *app_id) {
		char *base = short_app_id(app_id);
		name = base ? strdup(base) : NULL;
		for (unsigned n = 2; name && buffer_name_taken(server, view, name); n++) {
			free(name);
			name = str_printf("%s<%u>", base, n);
		}
		free(base);
	} else {
		if (view->fallback_id == 0) {
			view->fallback_id = ++server->fallback_counter;
		}
		name = str_printf("%sbuffer #%u", "", view->fallback_id);
	}
	buffer_set_name(view, name);
}

/* Window rules matching this window, for those without a parent of their own */
static void view_match_rules(struct akasha_view *view, bool *floating, bool *background) {
	struct akasha_config *c = &view->server->config;
	const char *app_id = view_app_id(view), *title = view_title(view);
	*floating = *background = false;
	if (view_app_parent(view)) {
		return;
	}
	for (size_t i = 0; i < c->n_rules; i++) {
		struct window_rule *r = &c->rules[i];
		if ((!r->app_id || fnmatch(r->app_id, app_id ? app_id : "", 0) == 0) &&
				(!r->title || fnmatch(r->title, title ? title : "", 0) == 0)) {
			*floating |= r->floating;
			*background |= r->background;
		}
	}
}

/* sized like a dialog from the start, not like a buffer */
bool view_rule_floats(struct akasha_view *view) {
	bool floating, background;
	view_match_rules(view, &floating, &background);
	return floating;
}

/* Names go into IPC lines, logs and the overlay (pango won't draw invalid
 * UTF-8): no control characters, well-formed UTF-8 */
static bool valid_name(const char *s) {
	const unsigned char *p = (const unsigned char *)s;
	while (*p) {
		if (*p < 0x20 || *p == 0x7f) {
			return false;
		}
		int n = *p < 0x80 ? 0 : (*p & 0xe0) == 0xc0 ? 1 : (*p & 0xf0) == 0xe0 ? 2 :
			(*p & 0xf8) == 0xf0 ? 3 : -1;
		if (n < 0 || (n == 1 && *p < 0xc2) || (n == 3 && *p > 0xf4)) {
			return false;
		}
		/* overlong 3- and 4-byte forms, surrogates, past U+10FFFF */
		if ((n == 2 && *p == 0xe0 && p[1] < 0xa0) || (n == 2 && *p == 0xed && p[1] >= 0xa0) ||
				(n == 3 && *p == 0xf0 && p[1] < 0x90) || (n == 3 && *p == 0xf4 && p[1] >= 0x90)) {
			return false;
		}
		p++;
		for (int i = 0; i < n; i++, p++) {
			if ((*p & 0xc0) != 0x80) {
				return false;
			}
		}
	}
	return true;
}

/* Emacsy rename-buffer */
const char *buffer_rename(struct akasha_view *view, const char *name) {
	if (!valid_name(name)) {
		return "invalid name";
	}
	if (*name && buffer_name_taken(view->server, view, name)) {
		return "name taken";
	}
	free(view->custom_name);
	view->custom_name = *name ? strdup(name) : NULL;
	buffer_update_name(view);
	return NULL;
}

struct akasha_view *buffer_by_name(struct akasha_server *server, const char *name) {
	struct akasha_view *view;
	wl_list_for_each(view, &server->buffers, link) {
		if (view->name && strcmp(view->name, name) == 0) {
			return view;
		}
	}
	return NULL;
}

/* buffers with fixed-size windows should be centered */
static void buffer_origin(struct akasha_view *view, struct wlr_box box, int *x, int *y) {
	*x = box.x;
	*y = box.y;
	if (view->type != VIEW_XDG) {
		return;
	}
	struct wlr_box geo = view_geometry(view);
	if (geo.width > 0 && geo.width < box.width) {
		*x += (box.width - geo.width) / 2;
	}
	if (geo.height > 0 && geo.height < box.height) {
		*y += (box.height - geo.height) / 2;
	}
}

/* In a pane on a lit screen, and not behind another buffer's fullscreen */
static bool buffer_seen(struct akasha_view *buffer) {
	if (!buffer->pane || buffer->pane->output->powered_off) {
		return false;
	}
	struct akasha_view *other;
	wl_list_for_each(other, &buffer->server->buffers, link) {
		if (other != buffer && other->fullscreen && other->pane &&
				other->pane->output == buffer->pane->output) {
			return false;
		}
	}
	return true;
}

/* On screen: a buffer in sight, a dialog over one, or an X11 menu */
bool view_seen(struct akasha_view *view) {
	if (!view->mapped) {
		return false;
	}
#ifdef XWAYLAND
	if (view->unmanaged) {
		return true;
	}
#endif
	return buffer_seen(view_root(view));
}

static void view_set_suspended(struct akasha_view *view, bool suspended) {
	if (view->type != VIEW_XDG || !view->xdg_toplevel->base->initialized ||
			view->xdg_toplevel->scheduled.suspended == suspended) {
		return;
	}
	wlr_xdg_toplevel_set_suspended(view->xdg_toplevel, suspended);
}

/* Where a visible buffer goes: its pane, or its whole output when fullscreen */
static struct wlr_box buffer_box(struct akasha_view *view) {
	return view->fullscreen ? output_box(view->pane->output) : view->pane->box;
}

void buffer_reposition(struct akasha_view *view) {
	if (!view->pane) {
		return;
	}
	struct wlr_box geo = view_geometry(view);
	int x, y;
	buffer_origin(view, buffer_box(view), &x, &y);
	wlr_scene_node_set_position(&view->scene_tree->node, x - geo.x, y - geo.y);
}

void dialog_center(struct akasha_view *view) {
	struct akasha_view *root = view_root(view);
	struct wlr_box box = root->pane ? buffer_box(root) : primary_box(view->server);
	struct wlr_box geo = view_geometry(view);
	int cx = box.x + (box.width - geo.width) / 2;
	int cy = box.y + (box.height - geo.height) / 2;
	/* moved with MOD+drag: the same offset from the centre, wherever its
	 * buffer is shown (another pane, after a split) */
	int x = cx + (view->moved ? view->move_dx : 0);
	int y = cy + (view->moved ? view->move_dy : 0);
	/* bigger than its pane (or moved off it): kept on the output (minus
	 * bars), top-left first */
	struct wlr_box out = !root->pane ? box : root->fullscreen ?
		output_box(root->pane->output) : output_usable(root->pane->output);
	if (x + geo.width > out.x + out.width) {
		x = out.x + out.width - geo.width;
	}
	if (y + geo.height > out.y + out.height) {
		y = out.y + out.height - geo.height;
	}
	x = x < out.x ? out.x : x;
	y = y < out.y ? out.y : y;
	view_place(view, x, y, 0, 0);
}

/* Where a dialog is now (its geometry's top-left), and so its offset from
 * the centre: what a MOD+drag starts from */
void dialog_offset(struct akasha_view *view, int *dx, int *dy) {
	struct akasha_view *root = view_root(view);
	struct wlr_box box = root->pane ? buffer_box(root) : primary_box(view->server);
	struct wlr_box geo = view_geometry(view);
	int nx = 0, ny = 0;
	wlr_scene_node_coords(&view->scene_tree->node, &nx, &ny);
	*dx = nx + geo.x - (box.x + (box.width - geo.width) / 2);
	*dy = ny + geo.y - (box.y + (box.height - geo.height) / 2);
}

static void borders_update(struct akasha_server *server) {
	struct akasha_pane *pane = server->focused_pane;
	bool show = pane && pane->output->root && pane->output->root->split != SPLIT_NONE;
	wlr_scene_node_set_enabled(&server->layer_border->node, show);
	if (!show) {
		return;
	}
	struct wlr_box b = pane->box;
	int w = server->config.border_width;
	struct wlr_box edges[4] = {
		{ b.x, b.y, b.width, w },
		{ b.x, b.y + b.height - w, b.width, w },
		{ b.x, b.y, w, b.height },
		{ b.x + b.width - w, b.y, w, b.height },
	};
	for (size_t i = 0; i < 4; i++) {
		wlr_scene_node_set_position(&server->border[i]->node, edges[i].x, edges[i].y);
		wlr_scene_rect_set_size(server->border[i], edges[i].width, edges[i].height);
	}
}

void arrange(struct akasha_server *server) {
	if (server->shutting_down) {
		return;
	}
	struct wlr_box full;
	wlr_output_layout_get_box(server->output_layout, NULL, &full);
	wlr_scene_node_set_position(&server->bg->node, full.x, full.y);
	wlr_scene_rect_set_size(server->bg, full.width, full.height);

	struct akasha_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		if (output->root) {
			pane_layout(output->root, output_usable(output));
		}
	}
	struct akasha_view *view;
	wl_list_for_each(view, &server->buffers, link) {
		/* switched away, or another pane on its output got focus */
		if (view->fullscreen && !fullscreen_allowed(view)) {
			view_set_fullscreen(view, false);
		}
		wlr_scene_node_set_enabled(&view->scene_tree->node, view->pane != NULL);
		if (view->pane) {
			view->is_new = false;
			struct wlr_box box = buffer_box(view);
			int x, y;
			buffer_origin(view, box, &x, &y);
			view_place(view, x, y, box.width, box.height);
		}
	}
	wl_list_for_each(view, &server->dialogs, link) {
		dialog_center(view);
	}
	/* Buffers nobody can see are told so, and can stop drawing */
	wl_list_for_each(view, &server->buffers, link) {
		view_set_suspended(view, !buffer_seen(view));
	}
	wl_list_for_each(view, &server->dialogs, link) {
		view_set_suspended(view, !buffer_seen(view_root(view)));
	}
	idle_inhibit_update(server);
	borders_update(server);
	input_cursor_refresh(server);
	toplevels_sync(server);
}
void focus_view(struct akasha_server *server, struct akasha_view *view) {
	struct wlr_seat *seat = server->seat;
	struct wlr_surface *surface = view ? view_surface(view) : NULL;

	if (server->focused == view &&
			seat->keyboard_state.focused_surface == surface) {
		return;
	}
	if (server->focused && server->focused != view) {
		view_set_activated(server->focused, false);
	}
	server->focused = view;
	if (view == NULL || surface == NULL) {
		wlr_seat_keyboard_notify_clear_focus(seat);
		return;
	}

	wlr_scene_node_raise_to_top(&view->scene_tree->node);
	view_set_activated(view, true);
	if (server->layer_focus || server->locked) {
		return;
	}
	keyboard_enter(server, surface, false);
}

static struct akasha_view *buffer_top_dialog(struct akasha_view *buffer) {
	struct akasha_view *view;
	wl_list_for_each(view, &buffer->server->dialogs, link) {
		if (view_root(view) == buffer) {
			return view;
		}
	}
	return NULL;
}

static void announce(struct akasha_server *server, struct akasha_view *view) {
	if (server->announced != view) {
		server->announced = view;
		const char *f[] = { "focused", view ? view->name : "" };
		ipc_event(server, f, 2);
	}
}

void buffer_show(struct akasha_view *buffer) {
	struct akasha_server *server = buffer->server;
	struct akasha_view *replaced = NULL; /* what the pane showed: it fades out */
	if (buffer->pane) {
		server->focused_pane = buffer->pane;
	} else if (server->focused_pane) {
		/* a dedicated pane keeps its buffer: this one goes to another pane */
		struct akasha_pane *target = pane_for_buffer(server);
		if (!target) {
			alog("every pane is dedicated; %s stays hidden", buffer->name);
			return;
		}
		server->focused_pane = target;
		replaced = target->view;
		pane_display(target, buffer);
	}
	wl_list_remove(&buffer->link);
	wl_list_insert(&server->buffers, &buffer->link);
	arrange(server);
	if (!buffer->pane) {
		return;
	}
	if (replaced && !replaced->pane) {
		fade_switch(server, replaced, buffer);
	}
	struct akasha_view *dialog = buffer_top_dialog(buffer);
	focus_view(server, dialog ? dialog : buffer);
	announce(server, buffer);
}

/* An app asking to be shown (xdg-activation, _NET_ACTIVE_WINDOW): its buffer, this dialog on top */
void view_activate(struct akasha_view *view) {
	if (view->is_dialog) {
		wl_list_remove(&view->link);
		wl_list_insert(&view->server->dialogs, &view->link);
	}
	buffer_show(view_root(view));
}

void refocus(struct akasha_server *server) {
	if (server->shutting_down) {
		return;
	}
	struct akasha_view *current = buffer_current(server);
	if (current) {
		buffer_show(current);
	} else {
		arrange(server);
		focus_view(server, NULL);
		announce(server, NULL);
	}
}

static void view_detach(struct akasha_view *view);
static void view_attach(struct akasha_view *view, bool fresh);

/* move dialogs out of this view scene tree so they can't be destroyed together */
void view_release_children(struct akasha_view *view) {
	struct akasha_view *child, *tmp;
	wl_list_for_each_safe(child, tmp, &view->server->dialogs, link) {
		if (child->scene_tree->node.parent == view->scene_tree) {
			view_detach(child);
			view_attach(child, false);
		}
	}
}

/* a dialog: its parent and the buffer at the top of its family are shown */
static bool view_becomes_dialog(struct akasha_view *view) {
	struct akasha_view *parent = view_parent(view);
	struct akasha_view *root = parent ? view_root(view) : NULL;
	return parent && parent->mapped && root && root->mapped && !root->is_dialog;
}

/* fresh: just mapped, rather than a dialog left behind by its parent */
static void view_attach(struct akasha_view *view, bool fresh) {
	struct akasha_server *server = view->server;
	bool background = false;
	if (fresh) {
		view_match_rules(view, &view->floating, &background);
		view->moved = false; /* mapped again: centred again */
	}
	if (view->floating) {
		/* over the current buffer, or a buffer itself if there is none */
		struct akasha_view *current = buffer_current(server);
		view->float_parent = current != view ? current : NULL;
	}
	struct akasha_view *root = view_root(view);
	view->req_w = view->req_h = -1;

	if (view_becomes_dialog(view)) {
		view->is_dialog = true;
		free(view->name);
		view->name = NULL;
		wlr_scene_node_reparent(&view->scene_tree->node, view_parent(view)->scene_tree);
		wlr_scene_node_set_enabled(&view->scene_tree->node, true);
		wl_list_insert(&server->dialogs, &view->link);
		dialog_center(view);
		alog(view_app_parent(view) ? "new dialog on buffer %s" :
			"new floating window on buffer %s", root->name);
		buffer_show(root);
	} else {
		view->is_dialog = false;
		wlr_scene_node_reparent(&view->scene_tree->node, server->layer_buffers);
		wl_list_insert(&server->buffers, &view->link);
		buffer_update_name(view);
		view_set_maximized(view);
		alog("new buffer: %s", view->name);
		const char *f[] = { "opened", view->name };
		ipc_event(server, f, 2);
		/* Don't steal the pane from someone who moved on while it was starting */
		uint64_t since = fresh ? launch_claim(server, view_startup_id(view)) : 0;
		if (!since) {
			/* nobody we know launched it: count from when it appeared */
			since = view->created_msec ? view->created_msec : now_msec();
		}
		struct akasha_pane *pane = server->focused_pane;
		if (fresh && pane && pane->view &&
				(background || !launch_still_waiting(server, since))) {
			view->is_new = true;
			/* right behind the current buffer, so toggle reaches it */
			wl_list_remove(&view->link);
			wl_list_insert(server->buffers.next, &view->link);
			alog("buffer %s opened in the background", view->name);
			arrange(server);
			return;
		}
		buffer_show(view);
		/* asked for fullscreen before mapping (mpv --fs, games) */
		if (view_wants_fullscreen(view)) {
			view_request_fullscreen(view, true);
		}
	}
}

static void view_detach(struct akasha_view *view) {
	wl_list_remove(&view->link);
	wl_list_init(&view->link);
	if (view->is_dialog) {
		wlr_scene_node_reparent(&view->scene_tree->node,
			view->server->layer_buffers);
	}
}

void view_handle_map(struct akasha_view *view) {
	view->mapped = true;
	view_attach(view, true);
	toplevel_add(view);
}

void view_handle_unmap(struct akasha_view *view) {
	struct akasha_server *server = view->server;
	toplevel_remove(view);
	bool was_buffer = !view->is_dialog;
	struct akasha_pane *pane = view->pane;
	view->mapped = false;
	view->float_parent = NULL;
	view->fullscreen = false; /* view_attach puts the tree back with the others */
	if (server->focused == view) {
		server->focused = NULL;
	}
	if (server->grab_view == view) {
		move_end(server);
	}
	if (server->announced == view) {
		server->announced = NULL;
	}
	if (pane) {
		pane_display(pane, NULL);
	}
	view_detach(view);
	pane_forget_view(server, view);
	if (was_buffer) {
		alog("buffer closed: %s", view->name);
		const char *f[] = { "closed", view->name };
		ipc_event(server, f, 2);
	}
	if (pane) {
		pane_buffer_gone(server, pane);
	}
	view_release_children(view);
	refocus(server);
}

void view_handle_set_title(struct wl_listener *listener, void *data) {
	struct akasha_view *view = wl_container_of(listener, view, set_title);
	toplevel_update(view);
	if (view->mapped && !view->is_dialog) {
		const char *title = view_title(view);
		const char *f[] = { "title", view->name, title ? title : "" };
		ipc_event(view->server, f, 3);
	}
}

void view_handle_set_app_id(struct wl_listener *listener, void *data) {
	struct akasha_view *view = wl_container_of(listener, view, set_app_id);
	toplevel_update(view);
	if (view->mapped && !view->is_dialog) {
		buffer_update_name(view);
	}
}

void view_handle_set_parent(struct wl_listener *listener, void *data) {
	struct akasha_view *view = wl_container_of(listener, view, set_parent);
	struct akasha_server *server = view->server;
	if (!view->mapped) {
		return;
	}
	bool to_dialog = view_becomes_dialog(view);
	if (!view->is_dialog && !to_dialog) {
		return; /* still a buffer */
	}
	if (!view->is_dialog) {
		/* a buffer turning into a dialog leaves its pane like a closed one */
		struct akasha_pane *pane = view->pane;
		if (view->fullscreen) {
			view_set_fullscreen(view, false);
		}
		if (pane) {
			pane_display(pane, NULL);
		}
		view_detach(view);
		pane_forget_view(server, view);
		alog("buffer %s became a dialog", view->name);
		const char *f[] = { "closed", view->name };
		ipc_event(server, f, 2);
		if (pane) {
			pane_display(pane, buffer_first_hidden(server));
		}
		view_attach(view, false);
		return;
	}
	view_detach(view);
	view_attach(view, false);
}
