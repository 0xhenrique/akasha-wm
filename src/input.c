#include <stdlib.h>
#include <time.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_primary_selection.h>
#include <wlr/types/wlr_virtual_keyboard_v1.h>
#include <wlr/types/wlr_virtual_pointer_v1.h>
#include "akasha.h"

#define IGNORED_MODS (WLR_MODIFIER_CAPS | WLR_MODIFIER_MOD2)

struct akasha_keyboard {
	struct wl_list link;
	struct akasha_server *server;
	struct wlr_keyboard *wlr_keyboard;
	bool is_virtual;
	struct wl_listener modifiers;
	struct wl_listener key;
	struct wl_listener destroy;
};

static bool is_modkey_sym(uint32_t modkey, xkb_keysym_t sym) {
	switch (modkey) {
	case WLR_MODIFIER_LOGO:
		return sym == XKB_KEY_Super_L || sym == XKB_KEY_Super_R;
	case WLR_MODIFIER_ALT:
		return sym == XKB_KEY_Alt_L || sym == XKB_KEY_Alt_R;
	case WLR_MODIFIER_CTRL:
		return sym == XKB_KEY_Control_L || sym == XKB_KEY_Control_R;
	default:
		return false;
	}
}

/* not configurable on purpose so its always available to get out */
static bool handle_builtin_binding(struct akasha_server *server,
		uint32_t mods, xkb_keysym_t sym) {
	/* not while locked because exiting would drop to the shell that started akasha */
	if (!server->locked && (sym == XKB_KEY_Terminate_Server ||
			(sym == XKB_KEY_BackSpace &&
			 mods == (WLR_MODIFIER_CTRL | WLR_MODIFIER_ALT)))) {
		alog("emergency exit");
		wl_display_terminate(server->wl_display);
		return true;
	}
	if (sym >= XKB_KEY_XF86Switch_VT_1 && sym <= XKB_KEY_XF86Switch_VT_12) {
		if (server->session) {
			wlr_session_change_vt(server->session, sym - XKB_KEY_XF86Switch_VT_1 + 1);
		}
		return true;
	}
	return false;
}

static bool handle_binding(struct akasha_server *server,
		uint32_t mods, xkb_keysym_t sym) {
	struct akasha_config *c = &server->config;
	for (size_t i = 0; i < c->n_bindings; i++) {
		uint32_t want = c->bindings[i].mods;
		if (want & MOD) {
			want = (want & ~MOD) | server->modkey;
		}
		/* with Shift, compare uppercased */
		xkb_keysym_t got = (mods & WLR_MODIFIER_SHIFT) ? xkb_keysym_to_upper(sym) : sym;
		if (want == mods && c->bindings[i].keysym == got) {
			c->bindings[i].func(server, &c->bindings[i].arg);
			return true;
		}
	}
	return false;
}

static void keyboard_handle_modifiers(struct wl_listener *listener, void *data) {
	struct akasha_keyboard *keyboard =
		wl_container_of(listener, keyboard, modifiers);
	struct akasha_server *server = keyboard->server;
	wlr_seat_set_keyboard(server->seat, keyboard->wlr_keyboard);
	/* drags swallow keyboard input; the overlay gets it anyway, unless locked */
	if (server->seat->drag && server->layer_focus && !server->locked) {
		wlr_seat_keyboard_send_modifiers(server->seat, &keyboard->wlr_keyboard->modifiers);
	} else {
		wlr_seat_keyboard_notify_modifiers(server->seat, &keyboard->wlr_keyboard->modifiers);
	}
}

static void keyboard_handle_key(struct wl_listener *listener, void *data) {
	struct akasha_keyboard *keyboard = wl_container_of(listener, keyboard, key);
	struct akasha_server *server = keyboard->server;
	struct wlr_keyboard_key_event *event = data;
	struct wlr_seat *seat = server->seat;

	uint32_t keycode = event->keycode + 8;
	const xkb_keysym_t *syms;
	int nsyms = xkb_state_key_get_syms(
		keyboard->wlr_keyboard->xkb_state, keycode, &syms);
	uint32_t mods = wlr_keyboard_get_modifiers(keyboard->wlr_keyboard) & ~IGNORED_MODS;
	bool pressed = event->state == WL_KEYBOARD_KEY_STATE_PRESSED;
	session_notify_activity(server);

	/* Modifier tap: armed when pressed alone, fired on release if nothing else happened */
	bool is_mod = nsyms > 0 && !server->locked && is_modkey_sym(server->modkey, syms[0]);
	if (pressed) {
		server->mod_tap_armed = is_mod && (mods & ~server->modkey) == 0;
	} else if (is_mod && server->mod_tap_armed) {
		server->mod_tap_armed = false;
		overlay_toggle(server, NULL);
	}

	bool handled = false;
	if (pressed) {
		for (int i = 0; i < nsyms && !handled; i++) {
			handled = handle_builtin_binding(server, mods, syms[i]) ||
				(!server->locked && handle_binding(server, mods, syms[i]));
		}
	}

	if (!handled) {
		wlr_seat_set_keyboard(seat, keyboard->wlr_keyboard);
		if (seat->drag && server->layer_focus && !server->locked) {
			wlr_seat_keyboard_send_key(seat, event->time_msec, event->keycode, event->state);
		} else {
			wlr_seat_keyboard_notify_key(seat, event->time_msec,
				event->keycode, event->state);
		}
	}
}

static void keyboard_handle_destroy(struct wl_listener *listener, void *data) {
	struct akasha_keyboard *keyboard =
		wl_container_of(listener, keyboard, destroy);
	wl_list_remove(&keyboard->modifiers.link);
	wl_list_remove(&keyboard->key.link);
	wl_list_remove(&keyboard->destroy.link);
	wl_list_remove(&keyboard->link);
	free(keyboard);
}

static void keyboard_configure(struct akasha_keyboard *keyboard) {
	struct akasha_config *c = &keyboard->server->config;
	struct xkb_rule_names names = {
		.layout = c->xkb_layout, .variant = c->xkb_variant,
		.options = c->xkb_options, .model = c->xkb_model,
	};
	struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct xkb_keymap *keymap = xkb_keymap_new_from_names(context, &names,
		XKB_KEYMAP_COMPILE_NO_FLAGS);
	if (!keymap) {
		alog("invalid keyboard layout in config; using the default");
		keymap = xkb_keymap_new_from_names(context, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
	}
	wlr_keyboard_set_keymap(keyboard->wlr_keyboard, keymap);
	xkb_keymap_unref(keymap);
	xkb_context_unref(context);
	wlr_keyboard_set_repeat_info(keyboard->wlr_keyboard, c->repeat_rate, c->repeat_delay);
}

void input_apply_config(struct akasha_server *server) {
	struct akasha_keyboard *keyboard;
	wl_list_for_each(keyboard, &server->keyboards, link) {
		if (!keyboard->is_virtual) {
			keyboard_configure(keyboard);
		}
	}
}

/* Virtual keyboards keymaps */
static void new_keyboard(struct akasha_server *server,
		struct wlr_input_device *device, bool set_keymap) {
	struct wlr_keyboard *wlr_keyboard = wlr_keyboard_from_input_device(device);

	struct akasha_keyboard *keyboard = calloc(1, sizeof(*keyboard));
	keyboard->server = server;
	keyboard->wlr_keyboard = wlr_keyboard;
	keyboard->is_virtual = !set_keymap;
	if (set_keymap) {
		keyboard_configure(keyboard);
	}

	keyboard->modifiers.notify = keyboard_handle_modifiers;
	wl_signal_add(&wlr_keyboard->events.modifiers, &keyboard->modifiers);
	keyboard->key.notify = keyboard_handle_key;
	wl_signal_add(&wlr_keyboard->events.key, &keyboard->key);
	keyboard->destroy.notify = keyboard_handle_destroy;
	wl_signal_add(&device->events.destroy, &keyboard->destroy);

	wlr_seat_set_keyboard(server->seat, keyboard->wlr_keyboard);
	wl_list_insert(&server->keyboards, &keyboard->link);
}

static void handle_new_input(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, new_input);
	struct wlr_input_device *device = data;
	switch (device->type) {
	case WLR_INPUT_DEVICE_KEYBOARD:
		new_keyboard(server, device, true);
		break;
	case WLR_INPUT_DEVICE_POINTER:
		wlr_cursor_attach_input_device(server->cursor, device);
		break;
	default:
		break;
	}
	uint32_t caps = WL_SEAT_CAPABILITY_POINTER;
	if (!wl_list_empty(&server->keyboards)) {
		caps |= WL_SEAT_CAPABILITY_KEYBOARD;
	}
	wlr_seat_set_capabilities(server->seat, caps);
}

static void handle_new_virtual_keyboard(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, new_virtual_keyboard);
	struct wlr_virtual_keyboard_v1 *vk = data;
	new_keyboard(server, &vk->keyboard.base, false);
	wlr_seat_set_capabilities(server->seat,
		WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);
}

static void handle_new_virtual_pointer(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, new_virtual_pointer);
	struct wlr_virtual_pointer_v1_new_pointer_event *event = data;
	wlr_cursor_attach_input_device(server->cursor, &event->new_pointer->pointer.base);
}

static void handle_request_cursor(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, request_cursor);
	struct wlr_seat_pointer_request_set_cursor_event *event = data;
	if (server->seat->pointer_state.focused_client == event->seat_client) {
		wlr_cursor_set_surface(server->cursor, event->surface,
			event->hotspot_x, event->hotspot_y);
	}
}

static void handle_pointer_focus_change(struct wl_listener *listener, void *data) {
	struct akasha_server *server =
		wl_container_of(listener, server, pointer_focus_change);
	struct wlr_seat_pointer_focus_change_event *event = data;
	if (event->new_surface == NULL) {
		wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
	}
}

static void handle_request_set_selection(struct wl_listener *listener, void *data) {
	struct akasha_server *server =
		wl_container_of(listener, server, request_set_selection);
	struct wlr_seat_request_set_selection_event *event = data;
	wlr_seat_set_selection(server->seat, event->source, event->serial);
}

static void handle_request_set_primary_selection(struct wl_listener *listener,
		void *data) {
	struct akasha_server *server =
		wl_container_of(listener, server, request_set_primary_selection);
	struct wlr_seat_request_set_primary_selection_event *event = data;
	wlr_seat_set_primary_selection(server->seat, event->source, event->serial);
}

static void handle_request_start_drag(struct wl_listener *listener, void *data) {
	struct akasha_server *server =
		wl_container_of(listener, server, request_start_drag);
	struct wlr_seat_request_start_drag_event *event = data;
	if (wlr_seat_validate_pointer_grab_serial(server->seat,
			event->origin, event->serial)) {
		wlr_seat_start_pointer_drag(server->seat, event->drag, event->serial);
	} else {
		wlr_data_source_destroy(event->drag->source);
	}
}

static void drag_refocus(void *data) {
	struct akasha_server *server = data;
	if (server->locked) {
		/* never the overlay or a buffer under the lock screen */
		session_lock_refocus(server);
	} else if (server->layer_focus) {
		struct wlr_keyboard *kb = wlr_seat_get_keyboard(server->seat);
		wlr_seat_keyboard_notify_enter(server->seat, server->layer_focus,
			kb ? kb->keycodes : NULL, kb ? kb->num_keycodes : 0,
			kb ? &kb->modifiers : NULL);
	} else {
		refocus(server);
	}
}

static void handle_drag_destroy(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, drag_destroy);
	wl_list_remove(&server->drag_destroy.link);
	if (server->shutting_down) {
		return;
	}
	wl_event_loop_add_idle(wl_display_get_event_loop(server->wl_display),
		drag_refocus, server);
}

static void handle_start_drag(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, start_drag);
	struct wlr_drag *drag = data;
	server->drag_destroy.notify = handle_drag_destroy;
	wl_signal_add(&drag->events.destroy, &server->drag_destroy);
	if (drag->icon) {
		wlr_scene_drag_icon_create(server->layer_drag, drag->icon);
	}
	wlr_scene_node_set_position(&server->layer_drag->node,
		server->cursor->x, server->cursor->y);
}

static struct akasha_view *view_at(struct akasha_server *server,
		double lx, double ly, struct wlr_surface **surface,
		double *sx, double *sy) {
	struct wlr_scene_node *node = NULL;
	struct wlr_scene_tree *layers[] = {
		server->layer_overlay, server->layer_unmanaged, server->layer_top,
		server->layer_buffers, server->layer_bottom, server->layer_background,
	};
	if (server->locked) {
		node = wlr_scene_node_at(&server->layer_lock->node, lx, ly, sx, sy);
		if (node && node->type == WLR_SCENE_NODE_RECT) {
			node = NULL;
		}
	}
	for (size_t i = 0; i < LENGTH(layers) && !node && !server->locked; i++) {
		node = wlr_scene_node_at(&layers[i]->node, lx, ly, sx, sy);
	}
	if (node == NULL || node->type != WLR_SCENE_NODE_BUFFER) {
		return NULL;
	}
	struct wlr_scene_surface *scene_surface =
		wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(node));
	if (!scene_surface) {
		return NULL;
	}
	*surface = scene_surface->surface;
	struct wlr_scene_tree *tree = node->parent;
	while (tree != NULL && tree->node.data == NULL) {
		tree = tree->node.parent;
	}
	return tree ? tree->node.data : NULL;
}

static void process_cursor_motion(struct akasha_server *server, uint32_t time) {
	wlr_scene_node_set_position(&server->layer_drag->node,
		server->cursor->x, server->cursor->y);

	double sx, sy;
	struct wlr_surface *surface = NULL;
	view_at(server, server->cursor->x, server->cursor->y, &surface, &sx, &sy);
	if (surface) {
		wlr_seat_pointer_notify_enter(server->seat, surface, sx, sy);
		wlr_seat_pointer_notify_motion(server->seat, time, sx, sy);
	} else {
		wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
		wlr_seat_pointer_clear_focus(server->seat);
	}
}

static void handle_cursor_motion(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, cursor_motion);
	struct wlr_pointer_motion_event *event = data;
	session_notify_activity(server);
	session_relative_motion(server, event->time_msec, event->delta_x, event->delta_y,
		event->unaccel_dx, event->unaccel_dy);
	double dx = event->delta_x, dy = event->delta_y;
	if (constraint_apply(server, &dx, &dy)) {
		wlr_cursor_move(server->cursor, &event->pointer->base, dx, dy);
		process_cursor_motion(server, event->time_msec);
	}
}

static void handle_cursor_motion_absolute(struct wl_listener *listener, void *data) {
	struct akasha_server *server =
		wl_container_of(listener, server, cursor_motion_absolute);
	struct wlr_pointer_motion_absolute_event *event = data;
	session_notify_activity(server);
	double lx, ly;
	wlr_cursor_absolute_to_layout_coords(server->cursor, &event->pointer->base,
		event->x, event->y, &lx, &ly);
	double dx = lx - server->cursor->x, dy = ly - server->cursor->y;
	if (constraint_apply(server, &dx, &dy)) {
		wlr_cursor_move(server->cursor, &event->pointer->base, dx, dy);
		process_cursor_motion(server, event->time_msec);
	}
}

static void handle_cursor_button(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, cursor_button);
	struct wlr_pointer_button_event *event = data;
	server->mod_tap_armed = false;
	session_notify_activity(server);

	if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
		double sx, sy;
		struct wlr_surface *surface = NULL;
		struct akasha_view *view = view_at(server,
			server->cursor->x, server->cursor->y, &surface, &sx, &sy);
		bool managed = view != NULL;
#ifdef XWAYLAND
		managed = managed && !view->unmanaged;
#endif
		if (managed && view->mapped && !server->locked) {
			struct akasha_view *root = view_root(view);
			if (view->is_dialog) {
				wl_list_remove(&view->link);
				wl_list_insert(&server->dialogs, &view->link);
			}
			if (root->pane && root->pane != server->focused_pane) {
				buffer_show(root);
			}
			focus_view(server, view);
		} else if (!view && !server->locked && !server->layer_focus) {
			struct akasha_pane *pane = pane_at(server, server->cursor->x, server->cursor->y);
			if (pane && pane != server->focused_pane) {
				server->focused_pane = pane;
				refocus(server);
			}
		}
	}

	wlr_seat_pointer_notify_button(server->seat,
		event->time_msec, event->button, event->state);
}

static void handle_cursor_axis(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, cursor_axis);
	struct wlr_pointer_axis_event *event = data;
	session_notify_activity(server);
	wlr_seat_pointer_notify_axis(server->seat, event->time_msec,
		event->orientation, event->delta, event->delta_discrete,
		event->source, event->relative_direction);
}

static void handle_cursor_frame(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, cursor_frame);
	wlr_seat_pointer_notify_frame(server->seat);
}

/* revaluate what is under the cursor after the layout changes */
void input_cursor_refresh(struct akasha_server *server) {
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	process_cursor_motion(server, now.tv_sec * 1000 + now.tv_nsec / 1000000);
}

void input_init(struct akasha_server *server) {
	server->cursor = wlr_cursor_create();
	wlr_cursor_attach_output_layout(server->cursor, server->output_layout);
	server->cursor_mgr = wlr_xcursor_manager_create(NULL, 24);
	wlr_xcursor_manager_load(server->cursor_mgr, 1);

	server->cursor_motion.notify = handle_cursor_motion;
	wl_signal_add(&server->cursor->events.motion, &server->cursor_motion);
	server->cursor_motion_absolute.notify = handle_cursor_motion_absolute;
	wl_signal_add(&server->cursor->events.motion_absolute, &server->cursor_motion_absolute);
	server->cursor_button.notify = handle_cursor_button;
	wl_signal_add(&server->cursor->events.button, &server->cursor_button);
	server->cursor_axis.notify = handle_cursor_axis;
	wl_signal_add(&server->cursor->events.axis, &server->cursor_axis);
	server->cursor_frame.notify = handle_cursor_frame;
	wl_signal_add(&server->cursor->events.frame, &server->cursor_frame);

	wl_list_init(&server->keyboards);
	server->new_input.notify = handle_new_input;
	wl_signal_add(&server->backend->events.new_input, &server->new_input);

	server->seat = wlr_seat_create(server->wl_display, "seat0");
	/* there is always a cursor even before any pointer device appears */
	wlr_seat_set_capabilities(server->seat, WL_SEAT_CAPABILITY_POINTER);
	struct wlr_virtual_keyboard_manager_v1 *vkm =
		wlr_virtual_keyboard_manager_v1_create(server->wl_display);
	server->new_virtual_keyboard.notify = handle_new_virtual_keyboard;
	wl_signal_add(&vkm->events.new_virtual_keyboard, &server->new_virtual_keyboard);
	struct wlr_virtual_pointer_manager_v1 *vpm =
		wlr_virtual_pointer_manager_v1_create(server->wl_display);
	server->new_virtual_pointer.notify = handle_new_virtual_pointer;
	wl_signal_add(&vpm->events.new_virtual_pointer, &server->new_virtual_pointer);
	server->request_cursor.notify = handle_request_cursor;
	wl_signal_add(&server->seat->events.request_set_cursor, &server->request_cursor);
	server->pointer_focus_change.notify = handle_pointer_focus_change;
	wl_signal_add(&server->seat->pointer_state.events.focus_change,
		&server->pointer_focus_change);
	server->request_set_selection.notify = handle_request_set_selection;
	wl_signal_add(&server->seat->events.request_set_selection,
		&server->request_set_selection);
	server->request_set_primary_selection.notify = handle_request_set_primary_selection;
	wl_signal_add(&server->seat->events.request_set_primary_selection,
		&server->request_set_primary_selection);
	server->request_start_drag.notify = handle_request_start_drag;
	wl_signal_add(&server->seat->events.request_start_drag, &server->request_start_drag);
	server->start_drag.notify = handle_start_drag;
	wl_signal_add(&server->seat->events.start_drag, &server->start_drag);
}

void input_finish(struct akasha_server *server) {
	wl_list_remove(&server->cursor_motion.link);
	wl_list_remove(&server->cursor_motion_absolute.link);
	wl_list_remove(&server->cursor_button.link);
	wl_list_remove(&server->cursor_axis.link);
	wl_list_remove(&server->cursor_frame.link);
	wl_list_remove(&server->new_input.link);
	wl_list_remove(&server->new_virtual_keyboard.link);
	wl_list_remove(&server->new_virtual_pointer.link);
	wl_list_remove(&server->request_cursor.link);
	wl_list_remove(&server->pointer_focus_change.link);
	wl_list_remove(&server->request_set_selection.link);
	wl_list_remove(&server->request_set_primary_selection.link);
	wl_list_remove(&server->request_start_drag.link);
	wl_list_remove(&server->start_drag.link);
	wlr_xcursor_manager_destroy(server->cursor_mgr);
	wlr_cursor_destroy(server->cursor);
}
