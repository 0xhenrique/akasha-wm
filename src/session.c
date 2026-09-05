#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wlr/types/wlr_cursor_shape_v1.h>
#include <wlr/types/wlr_data_control_v1.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_ext_data_control_v1.h>
#include <wlr/types/wlr_ext_image_capture_source_v1.h>
#include <wlr/types/wlr_ext_image_copy_capture_v1.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_gamma_control_v1.h>
#include <wlr/types/wlr_idle_inhibit_v1.h>
#include <wlr/types/wlr_idle_notify_v1.h>
#include <wlr/types/wlr_presentation_time.h>
#include <wlr/types/wlr_relative_pointer_v1.h>
#include <wlr/types/wlr_session_lock_v1.h>
#include <wlr/types/wlr_single_pixel_buffer_v1.h>
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#ifdef XWAYLAND
#include <wlr/xwayland.h>
#endif
#include "akasha.h"

static const float lock_color[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
static const float lock_abandoned_color[4] = { 0.35f, 0.0f, 0.0f, 1.0f };

struct lock_surface {
	struct akasha_server *server;
	struct wlr_session_lock_surface_v1 *lock_surface;
	struct wlr_scene_tree *tree;
	struct wl_listener map;
	struct wl_listener destroy;
};

bool session_locked(struct akasha_server *server) {
	return server->locked;
}

static void lock_focus(struct akasha_server *server, struct wlr_surface *surface) {
	struct wlr_keyboard *kb = wlr_seat_get_keyboard(server->seat);
	wlr_seat_keyboard_notify_enter(server->seat, surface,
		kb ? kb->keycodes : NULL, kb ? kb->num_keycodes : 0,
		kb ? &kb->modifiers : NULL);
}

void session_lock_arrange(struct akasha_server *server) {
	if (!server->locked) {
		return;
	}
	struct wlr_box full;
	wlr_output_layout_get_box(server->output_layout, NULL, &full);
	wlr_scene_node_set_position(&server->lock_bg->node, full.x, full.y);
	wlr_scene_rect_set_size(server->lock_bg, full.width, full.height);
	if (!server->lock) {
		return;
	}
	struct wlr_session_lock_surface_v1 *ls;
	wl_list_for_each(ls, &server->lock->surfaces, link) {
		struct wlr_box box;
		wlr_output_layout_get_box(server->output_layout, ls->output, &box);
		struct lock_surface *s = ls->data;
		if (s) {
			wlr_scene_node_set_position(&s->tree->node, box.x, box.y);
		}
		wlr_session_lock_surface_v1_configure(ls, box.width, box.height);
	}
}

/* Keyboard to a mapped lock surface; nobody gets it if none is mapped */
void session_lock_refocus(struct akasha_server *server) {
	if (server->lock) {
		struct wlr_session_lock_surface_v1 *ls;
		wl_list_for_each(ls, &server->lock->surfaces, link) {
			if (ls->data && ls->surface->mapped) {
				lock_focus(server, ls->surface);
				return;
			}
		}
	}
	wlr_seat_keyboard_notify_clear_focus(server->seat);
}

static void handle_lock_surface_map(struct wl_listener *listener, void *data) {
	struct lock_surface *s = wl_container_of(listener, s, map);
	struct wlr_surface *focused = s->server->seat->keyboard_state.focused_surface;
	if (!focused || !wlr_session_lock_surface_v1_try_from_wlr_surface(focused)) {
		lock_focus(s->server, s->lock_surface->surface);
	}
}

static void handle_lock_surface_destroy(struct wl_listener *listener, void *data) {
	struct lock_surface *s = wl_container_of(listener, s, destroy);
	struct akasha_server *server = s->server;
	wl_list_remove(&s->map.link);
	wl_list_remove(&s->destroy.link);
	s->lock_surface->data = NULL;
	free(s);

	if (server->locked) {
		session_lock_refocus(server);
	}
}

static void handle_new_lock_surface(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, new_lock_surface);
	struct wlr_session_lock_surface_v1 *ls = data;

	struct lock_surface *s = calloc(1, sizeof(*s));
	s->server = server;
	s->lock_surface = ls;
	s->tree = wlr_scene_subsurface_tree_create(server->layer_lock, ls->surface);
	ls->data = s;
	s->map.notify = handle_lock_surface_map;
	wl_signal_add(&ls->surface->events.map, &s->map);
	s->destroy.notify = handle_lock_surface_destroy;
	wl_signal_add(&ls->events.destroy, &s->destroy);
	session_lock_arrange(server);
}

static void lock_release(struct akasha_server *server) {
	wl_list_remove(&server->new_lock_surface.link);
	wl_list_remove(&server->lock_unlock.link);
	wl_list_remove(&server->lock_destroy.link);
	server->lock = NULL;
}

static void handle_unlock(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, lock_unlock);
	lock_release(server);
	server->locked = false;
	idle_inhibit_update(server);
	wlr_scene_node_set_enabled(&server->layer_lock->node, false);
	wlr_seat_keyboard_notify_clear_focus(server->seat);
	if (server->layer_focus) {
		lock_focus(server, server->layer_focus);
	} else {
		refocus(server);
	}
	alog("session unlocked");
}

/* The locker died without unlocking: stay locked, until another locker takes over. */
static void handle_lock_destroy(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, lock_destroy);
	lock_release(server);
	wlr_scene_rect_set_color(server->lock_bg, lock_abandoned_color);
	alog("locker exited without unlocking");
}

static void handle_new_lock(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, new_lock);
	struct wlr_session_lock_v1 *lock = data;
	if (server->lock) {
		wlr_session_lock_v1_destroy(lock);
		return;
	}
	server->lock = lock;
	server->locked = true;
	idle_inhibit_update(server); /* nothing behind the lock counts */
	server->new_lock_surface.notify = handle_new_lock_surface;
	wl_signal_add(&lock->events.new_surface, &server->new_lock_surface);
	server->lock_unlock.notify = handle_unlock;
	wl_signal_add(&lock->events.unlock, &server->lock_unlock);
	server->lock_destroy.notify = handle_lock_destroy;
	wl_signal_add(&lock->events.destroy, &server->lock_destroy);

	wlr_scene_rect_set_color(server->lock_bg, lock_color);
	wlr_scene_node_set_enabled(&server->layer_lock->node, true);
	/* A drag grabs keyboard focus: while it lasts, focus could not move to
	 * the lock surface and keys would keep going to whoever had them.
	 * Destroying the source cancels the drag and tells its client. */
	if (server->seat->drag) {
		wlr_data_source_destroy(server->seat->drag->source);
	}
	wlr_seat_pointer_end_grab(server->seat);
	wlr_seat_keyboard_end_grab(server->seat);
	wlr_seat_touch_end_grab(server->seat);
	wlr_seat_keyboard_notify_clear_focus(server->seat);
	session_lock_arrange(server);
	/* The opaque background goes up in the same frame, so nothing leaks */
	wlr_session_lock_v1_send_locked(lock);
	alog("session locked");
}

/*
 * Launches: spawn hands each child an xdg-activation token (XDG_ACTIVATION_TOKEN,
 * DESKTOP_STARTUP_ID), so we know when the window it opens was asked for. A new
 * window takes the pane only if the user is still waiting for it: no key press
 * or buffer switch since a grace period after the launch.
 */
#define LAUNCH_GRACE_MSEC 1000

struct launch {
	struct wl_list link;
	struct wlr_xdg_activation_token_v1 *token;
	uint64_t time_msec;
	bool claimed;
	struct wl_listener destroy;
};

uint64_t now_msec(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

void user_activity(struct akasha_server *server) {
	server->last_activity_msec = now_msec();
}

bool launch_still_waiting(struct akasha_server *server, uint64_t launched_msec) {
	return server->last_activity_msec <= launched_msec + LAUNCH_GRACE_MSEC;
}

/* wlroots drops tokens once used or after 30s */
static void handle_launch_destroy(struct wl_listener *listener, void *data) {
	struct launch *launch = wl_container_of(listener, launch, destroy);
	launch->token->data = NULL;
	wl_list_remove(&launch->destroy.link);
	wl_list_remove(&launch->link);
	free(launch);
}

/* A token for a child about to be spawned; NULL if none could be made */
const char *launch_new(struct akasha_server *server) {
	struct wlr_xdg_activation_token_v1 *token =
		wlr_xdg_activation_token_v1_create(server->activation);
	if (!token) {
		return NULL;
	}
	struct launch *launch = calloc(1, sizeof(*launch));
	launch->token = token;
	launch->time_msec = now_msec();
	token->data = launch;
	launch->destroy.notify = handle_launch_destroy;
	wl_signal_add(&token->events.destroy, &launch->destroy);
	wl_list_insert(&server->launches, &launch->link);
	return wlr_xdg_activation_token_v1_get_name(token);
}

/*
 * When the window just mapped was launched, 0 if unknown. X11 windows name their
 * launch (_NET_STARTUP_ID); Wayland ones only send their token later, so they get
 * the newest launch nobody has claimed (commands without windows, like volume
 * keys, would make the oldest one wrong).
 */
uint64_t launch_claim(struct akasha_server *server, const char *startup_id) {
	struct launch *launch, *found = NULL;
	wl_list_for_each(launch, &server->launches, link) {
		if (startup_id && strcmp(startup_id,
				wlr_xdg_activation_token_v1_get_name(launch->token)) == 0) {
			found = launch;
			break;
		}
		if (!found && !launch->claimed && !startup_id) {
			found = launch;
		}
	}
	if (!found) {
		return 0;
	}
	found->claimed = true;
	return found->time_msec;
}

static void handle_request_activate(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, request_activate);
	struct wlr_xdg_activation_v1_request_activate_event *event = data;
	struct launch *launch = event->token->data;
	if (server->locked) {
		return;
	}
	/* Tokens from our launches are honored while the user still waits for them;
	 * others need a seat (an input event), so apps can't jump in front on their own. */
	if (launch ? !launch_still_waiting(server, launch->time_msec) : !event->token->seat) {
		return;
	}
	struct wlr_xdg_toplevel *t = wlr_xdg_toplevel_try_from_wlr_surface(event->surface);
	struct akasha_view *view = t ? view_from_xdg_toplevel(t) : NULL;
	if (view && view->mapped) {
		buffer_show(view_root(view));
	}
}

static void handle_cursor_shape(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, request_cursor_shape);
	struct wlr_cursor_shape_manager_v1_request_set_shape_event *event = data;
	if (event->seat_client == server->seat->pointer_state.focused_client) {
		wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr,
			wlr_cursor_shape_v1_name(event->shape));
	}
}

struct inhibitor {
	struct akasha_server *server;
	struct wlr_idle_inhibitor_v1 *inhibitor;
	struct wl_listener destroy;
};

/* A video in a hidden buffer shouldn't keep the screen on */
static bool inhibitor_counts(struct akasha_server *server, struct wlr_surface *surface) {
	surface = wlr_surface_get_root_surface(surface);
	struct wlr_xdg_surface *xdg;
	/* popups belong to whatever they pop out of */
	while ((xdg = wlr_xdg_surface_try_from_wlr_surface(surface)) &&
			xdg->role == WLR_XDG_SURFACE_ROLE_POPUP && xdg->popup->parent) {
		surface = wlr_surface_get_root_surface(xdg->popup->parent);
	}
	if (xdg && xdg->role == WLR_XDG_SURFACE_ROLE_TOPLEVEL) {
		struct akasha_view *view = view_from_xdg_toplevel(xdg->toplevel);
		return view && !server->locked && view_seen(view);
	}
#ifdef XWAYLAND
	struct wlr_xwayland_surface *xs = wlr_xwayland_surface_try_from_wlr_surface(surface);
	if (xs) {
		struct akasha_view *view = xs->data;
		return view && !server->locked && view_seen(view);
	}
#endif
	struct wlr_layer_surface_v1 *ls = wlr_layer_surface_v1_try_from_wlr_surface(surface);
	if (ls) {
		return !server->locked && surface->mapped;
	}
	return surface->mapped; /* lock surfaces and anything else we can't place */
}

/* Called whenever what's on screen may have changed; skips `going`, being destroyed */
static void idle_inhibit_update_except(struct akasha_server *server,
		struct wlr_idle_inhibitor_v1 *going) {
	bool inhibited = false;
	struct wlr_idle_inhibitor_v1 *inhibitor;
	wl_list_for_each(inhibitor, &server->idle_inhibit_mgr->inhibitors, link) {
		if (inhibitor != going && inhibitor_counts(server, inhibitor->surface)) {
			inhibited = true;
			break;
		}
	}
	wlr_idle_notifier_v1_set_inhibited(server->idle_notifier, inhibited);
}

void idle_inhibit_update(struct akasha_server *server) {
	if (server->idle_inhibit_mgr && !server->shutting_down) {
		idle_inhibit_update_except(server, NULL);
	}
}

static void handle_inhibitor_destroy(struct wl_listener *listener, void *data) {
	struct inhibitor *in = wl_container_of(listener, in, destroy);
	struct akasha_server *server = in->server;
	struct wlr_idle_inhibitor_v1 *going = in->inhibitor;
	wl_list_remove(&in->destroy.link);
	free(in);
	/* The inhibitor is still in the list while their destroy signal runs */
	if (!server->shutting_down) {
		idle_inhibit_update_except(server, going);
	}
}

static void handle_new_inhibitor(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, new_inhibitor);
	struct wlr_idle_inhibitor_v1 *inhibitor = data;
	struct inhibitor *in = calloc(1, sizeof(*in));
	in->server = server;
	in->inhibitor = inhibitor;
	in->destroy.notify = handle_inhibitor_destroy;
	wl_signal_add(&inhibitor->events.destroy, &in->destroy);
	idle_inhibit_update(server);
}

static void handle_set_gamma(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, set_gamma);
	struct wlr_gamma_control_manager_v1_set_gamma_event *event = data;
	struct akasha_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		if (output->wlr_output == event->output) {
			output->gamma_dirty = true;
			wlr_output_schedule_frame(event->output);
		}
	}
}

void session_notify_activity(struct akasha_server *server) {
	wlr_idle_notifier_v1_notify_activity(server->idle_notifier, server->seat);
}

void session_relative_motion(struct akasha_server *server, uint32_t time_msec,
		double dx, double dy, double udx, double udy) {
	wlr_relative_pointer_manager_v1_send_relative_motion(server->relative_pointer_mgr,
		server->seat, (uint64_t)time_msec * 1000, dx, dy, udx, udy);
}

void session_init(struct akasha_server *server) {
	struct wl_display *d = server->wl_display;

	wlr_data_control_manager_v1_create(d);
	wlr_ext_data_control_manager_v1_create(d, 1);
	wlr_presentation_create(d, server->backend, 2);
	wlr_single_pixel_buffer_manager_v1_create(d);
	wlr_fractional_scale_manager_v1_create(d, 1);
	wlr_ext_image_copy_capture_manager_v1_create(d, 1);
	wlr_ext_output_image_capture_source_manager_v1_create(d, 1);
	server->relative_pointer_mgr = wlr_relative_pointer_manager_v1_create(d);

	server->idle_notifier = wlr_idle_notifier_v1_create(d);
	server->idle_inhibit_mgr = wlr_idle_inhibit_v1_create(d);
	server->new_inhibitor.notify = handle_new_inhibitor;
	wl_signal_add(&server->idle_inhibit_mgr->events.new_inhibitor, &server->new_inhibitor);

	struct wlr_cursor_shape_manager_v1 *shape = wlr_cursor_shape_manager_v1_create(d, 1);
	server->request_cursor_shape.notify = handle_cursor_shape;
	wl_signal_add(&shape->events.request_set_shape, &server->request_cursor_shape);

	wl_list_init(&server->launches);
	server->activation = wlr_xdg_activation_v1_create(d);
	server->request_activate.notify = handle_request_activate;
	wl_signal_add(&server->activation->events.request_activate, &server->request_activate);

	server->gamma_mgr = wlr_gamma_control_manager_v1_create(d);
	server->set_gamma.notify = handle_set_gamma;
	wl_signal_add(&server->gamma_mgr->events.set_gamma, &server->set_gamma);

	server->layer_lock = wlr_scene_tree_create(&server->scene->tree);
	server->lock_bg = wlr_scene_rect_create(server->layer_lock, 0, 0, lock_color);
	wlr_scene_node_set_enabled(&server->layer_lock->node, false);
	struct wlr_session_lock_manager_v1 *lock_mgr = wlr_session_lock_manager_v1_create(d);
	server->new_lock.notify = handle_new_lock;
	wl_signal_add(&lock_mgr->events.new_lock, &server->new_lock);
}

void session_finish(struct akasha_server *server) {
	if (server->lock) {
		lock_release(server);
	}
	wl_list_remove(&server->new_inhibitor.link);
	wl_list_remove(&server->request_cursor_shape.link);
	wl_list_remove(&server->request_activate.link);
	wl_list_remove(&server->set_gamma.link);
	wl_list_remove(&server->new_lock.link);
}
