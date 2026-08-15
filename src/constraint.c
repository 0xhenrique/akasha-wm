#include <stdlib.h>
#include <wlr/types/wlr_pointer_constraints_v1.h>
#include <wlr/util/region.h>
#include "akasha.h"

struct constraint {
	struct akasha_server *server;
	struct wlr_pointer_constraint_v1 *constraint;
	struct wl_listener destroy;
};

static void deactivate(struct akasha_server *server) {
	struct wlr_pointer_constraint_v1 *c = server->active_constraint;
	if (!c) {
		return;
	}
	server->active_constraint = NULL;
	struct wlr_seat_pointer_state *ptr = &server->seat->pointer_state;
	/* A lock can ask for the cursor to reappear at a given spot */
	if (c->type == WLR_POINTER_CONSTRAINT_V1_LOCKED && c->current.cursor_hint.enabled &&
			ptr->focused_surface == c->surface) {
		double ox = server->cursor->x - ptr->sx, oy = server->cursor->y - ptr->sy;
		wlr_cursor_warp(server->cursor, NULL,
			ox + c->current.cursor_hint.x, oy + c->current.cursor_hint.y);
	}
	wlr_pointer_constraint_v1_send_deactivated(c);
}

/* Only the focused surface should hold the pointer */
static void constraint_update(struct akasha_server *server) {
	struct wlr_surface *surface = server->seat->keyboard_state.focused_surface;
	struct wlr_pointer_constraint_v1 *c = surface ?
		wlr_pointer_constraints_v1_constraint_for_surface(server->pointer_constraints,
			surface, server->seat) : NULL;
	if (c == server->active_constraint) {
		return;
	}
	deactivate(server);
	if (c) {
		server->active_constraint = c;
		wlr_pointer_constraint_v1_send_activated(c);
	}
}

bool constraint_apply(struct akasha_server *server, double *dx, double *dy) {
	struct wlr_pointer_constraint_v1 *c = server->active_constraint;
	struct wlr_seat_pointer_state *ptr = &server->seat->pointer_state;
	if (!c || ptr->focused_surface != c->surface) {
		return true;
	}
	if (c->type == WLR_POINTER_CONSTRAINT_V1_LOCKED) {
		return false;
	}
	double nx, ny;
	if (wlr_region_confine(&c->region, ptr->sx, ptr->sy, ptr->sx + *dx, ptr->sy + *dy, &nx, &ny)) {
		*dx = nx - ptr->sx;
		*dy = ny - ptr->sy;
	}
	return true;
}

static void handle_constraint_destroy(struct wl_listener *listener, void *data) {
	struct constraint *con = wl_container_of(listener, con, destroy);
	if (con->server->active_constraint == con->constraint) {
		con->server->active_constraint = NULL;
	}
	wl_list_remove(&con->destroy.link);
	free(con);
}

static void handle_new_constraint(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, new_pointer_constraint);
	struct wlr_pointer_constraint_v1 *c = data;
	struct constraint *con = calloc(1, sizeof(*con));
	con->server = server;
	con->constraint = c;
	con->destroy.notify = handle_constraint_destroy;
	wl_signal_add(&c->events.destroy, &con->destroy);
	constraint_update(server);
}

static void handle_keyboard_focus_change(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, keyboard_focus_change);
	constraint_update(server);
}

void constraint_init(struct akasha_server *server) {
	server->pointer_constraints = wlr_pointer_constraints_v1_create(server->wl_display);
	server->new_pointer_constraint.notify = handle_new_constraint;
	wl_signal_add(&server->pointer_constraints->events.new_constraint,
		&server->new_pointer_constraint);
	server->keyboard_focus_change.notify = handle_keyboard_focus_change;
	wl_signal_add(&server->seat->keyboard_state.events.focus_change,
		&server->keyboard_focus_change);
}

void constraint_finish(struct akasha_server *server) {
	wl_list_remove(&server->new_pointer_constraint.link);
	wl_list_remove(&server->keyboard_focus_change.link);
}
